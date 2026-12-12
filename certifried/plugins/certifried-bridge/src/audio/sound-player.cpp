#include "audio/sound-player.hpp"

#include "audio/sound-decoder.hpp"
#include "audio/sound-fetch.hpp"
#include "audio/wasapi-out.hpp"

#include <obs-module.h>

#include <audioclient.h>
#include <avrt.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace cf {

using nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {

constexpr std::size_t kMaxSoundBytes = 128u * 1024 * 1024; // a sound file bigger than this is not played
constexpr std::size_t kAheadFrames = kOutRate * 2;         // a sound's decoder stays at most 2 s ahead
constexpr std::size_t kStartFrames = kOutRate / 10;        // 100 ms decoded before a sound joins its device
constexpr auto kIdle = std::chrono::seconds(1);            // a silent device is let go after this
constexpr auto kShutdownWait = std::chrono::milliseconds(1500);

struct Voice {
	Voice(std::string soundId, float vol) : id(std::move(soundId)), volume(vol) {}
	const std::string id; // "" for a tone (no events)
	const float volume;

	std::mutex m;
	std::condition_variable room; // the mixer took samples
	std::vector<float> buf;       // interleaved stereo; [head, end) is still to play
	std::size_t head = 0;
	bool eof = false;     // the decoder is done: what is in buf is all
	std::string fail;     // the decoder failed part way (reported by the mixer, after sound.started)
	bool started = false; // mixer thread only

	std::atomic<bool> stop{false};     // stop now, say nothing more
	std::atomic<bool> terminal{false}; // ended or error was said (or nothing is to be said)

	std::size_t buffered() const { return (buf.size() - head) / 2; }
};

struct Output {
	explicit Output(std::string endpointId) : endpoint(std::move(endpointId))
	{
		wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	}
	~Output()
	{
		if (wake) {
			CloseHandle(wake);
		}
	}
	const std::string endpoint;
	HANDLE wake = nullptr;
	std::mutex m;
	std::vector<std::shared_ptr<Voice>> voices;
	bool closing = false;
};

struct ComScope {
	const bool ok;
	ComScope() : ok(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
	~ComScope()
	{
		if (ok) {
			CoUninitialize();
		}
	}
};

} // namespace

struct SoundCore : std::enable_shared_from_this<SoundCore> {
	explicit SoundCore(SoundPlayer::Callbacks callbacks) : cb(std::move(callbacks)) {}

	SoundPlayer::Callbacks cb;

	// Events: never after shutdown (the callback writes to the engine link, which goes away after it).
	std::mutex emitMutex;
	bool emitOff = false;

	std::mutex m;
	bool down = false;
	std::map<std::string, std::shared_ptr<Voice>> sounds; // by id; pruned once said ended/error
	std::vector<std::shared_ptr<Output>> outputs;
	int port = 0;
	std::string token;   // never logged
	std::string session; // never logged
	int threads = 0;
	std::condition_variable threadsDone;
	std::set<std::string> logged; // log lines said once per run

	std::mutex authMutex; // one /auth at a time
	std::atomic<int> decoded{0};

	// With emitMutex held.
	void emitLocked(const char *event, const json &data)
	{
		if (emitOff || !cb.event) {
			return;
		}
		try {
			cb.event(event, data);
		} catch (...) {
		}
	}

	void logOnce(const std::string &line)
	{
		{
			std::lock_guard<std::mutex> lock(m);
			if (!logged.insert(line).second) {
				return;
			}
		}
		blog(LOG_INFO, "[certifried-bridge] sound: %s", line.c_str());
	}

	// The check and the event happen under one lock, so a sound.started never follows its ended / error (a sound.stop
	// on the Qt thread can race the mixer's first samples).
	void started(Voice &v)
	{
		if (v.id.empty()) {
			return;
		}
		std::lock_guard<std::mutex> lock(emitMutex);
		if (!v.terminal.load()) {
			emitLocked("sound.started", json{{"id", v.id}});
		}
	}

	// The one ended / error a sound gets.
	void finish(Voice &v, const std::string &reason)
	{
		if (v.id.empty()) {
			return;
		}
		{
			std::lock_guard<std::mutex> lock(emitMutex);
			if (v.terminal.exchange(true) || v.stop.load()) {
				return;
			}
			emitLocked(reason.empty() ? "sound.ended" : "sound.error",
				   reason.empty() ? json{{"id", v.id}} : json{{"id", v.id}, {"reason", reason}});
		}
		if (!reason.empty()) {
			blog(LOG_INFO, "[certifried-bridge] sound: a sound could not play (%s)", reason.c_str());
		}
	}

	// Runs fn on a new thread, counted for shutdown. False when shutting down.
	bool spawn(std::function<void()> fn)
	{
		{
			std::lock_guard<std::mutex> lock(m);
			if (down) {
				return false;
			}
			++threads;
		}
		auto self = shared_from_this();
		try {
			std::thread([self, fn = std::move(fn)]() {
				try {
					fn();
				} catch (...) {
					blog(LOG_WARNING, "[certifried-bridge] sound: a sound thread failed");
				}
				std::lock_guard<std::mutex> lock(self->m);
				--self->threads;
				self->threadsDone.notify_all();
			}).detach();
		} catch (...) {
			std::lock_guard<std::mutex> lock(m);
			--threads;
			return false;
		}
		return true;
	}

	// A session for the current engine. `failed` is one /sounds/ refused (403): a different session made meanwhile is
	// used as it is; else /auth is asked once. "" when there is no engine or it said no.
	std::string sessionFor(const std::string &failed, int &enginePort)
	{
		std::lock_guard<std::mutex> auth(authMutex);
		std::string tok;
		{
			std::lock_guard<std::mutex> lock(m);
			enginePort = port;
			if (!session.empty() && session != failed) {
				return session;
			}
			tok = token;
		}
		if (enginePort <= 0 || tok.empty()) {
			return "";
		}
		const std::atomic<bool> never{false};
		const LoopbackResponse r = loopbackGet(enginePort, "/auth?t=" + tok, "", false, 0, never);
		if (r.result != LoopbackResponse::Result::Ok || r.status != 302) {
			logOnce("studio-engine did not give a session (status " + std::to_string(r.status) + ")");
			return "";
		}
		for (const std::string &c : r.setCookies) {
			const std::string s = sessionFromSetCookie(c, enginePort);
			if (!s.empty()) {
				std::lock_guard<std::mutex> lock(m);
				if (port == enginePort && token == tok) {
					session = s;
				}
				return s;
			}
		}
		return "";
	}

	// A sound's bytes from the engine's /sounds/. Empty with `reason` set (or "" when stopped).
	std::vector<unsigned char> fetchEngineSound(const std::string &path, Voice &v, std::string &reason)
	{
		std::string failed;
		for (int attempt = 0; attempt < 2; ++attempt) {
			int enginePort = 0;
			const std::string s = sessionFor(failed, enginePort);
			if (s.empty()) {
				reason = v.stop.load() ? "" : kSoundNetwork;
				return {};
			}
			LoopbackResponse r = loopbackGet(enginePort, path,
							 "cf_t_" + std::to_string(enginePort) + "=" + s, true,
							 kMaxSoundBytes, v.stop);
			switch (r.result) {
			case LoopbackResponse::Result::Aborted:
				reason = "";
				return {};
			case LoopbackResponse::Result::Failed:
				reason = kSoundNetwork;
				return {};
			case LoopbackResponse::Result::TooLarge:
				logOnce("a sound file over 128 MiB is not played");
				reason = kSoundMissing;
				return {};
			case LoopbackResponse::Result::Ok:
				break;
			}
			if (r.status == 200) {
				return std::move(r.body);
			}
			if (r.status == 403 && attempt == 0) {
				failed = s; // the engine no longer knows this session: ask for a new one, once
				continue;
			}
			reason = kSoundMissing; // 404 (no such sound), 403 again, ...
			return {};
		}
		reason = kSoundMissing;
		return {};
	}

	// The endpoint a sound or tone plays on now; "" when there is no audio device.
	std::string endpointOf(const std::string &sinkId, const std::string &sinkLabel)
	{
		const EndpointChoice choice = pickEndpoint(activeRenderEndpoints(), sinkId, sinkLabel);
		if (choice.fellBack) {
			logOnce("the chosen output device is not plugged in; using the default device");
		}
		return endpointFor(choice);
	}

	// Hands a voice to the mixer of its endpoint (made when needed). False when shutting down.
	bool attach(const std::shared_ptr<Voice> &v, const std::string &endpoint)
	{
		std::shared_ptr<Output> out;
		{
			std::lock_guard<std::mutex> lock(m);
			if (down) {
				return false;
			}
			for (const auto &o : outputs) {
				std::lock_guard<std::mutex> olock(o->m);
				if (o->endpoint == endpoint && !o->closing) {
					o->voices.push_back(v);
					SetEvent(o->wake);
					return true;
				}
			}
			out = std::make_shared<Output>(endpoint);
			if (!out->wake) {
				return false;
			}
			out->voices.push_back(v);
			outputs.push_back(out);
		}
		auto self = shared_from_this();
		if (!spawn([self, out]() { self->runOutput(out); })) {
			std::lock_guard<std::mutex> lock(m);
			outputs.erase(std::remove(outputs.begin(), outputs.end(), out), outputs.end());
			return false;
		}
		return true;
	}

	// The output's voices end with playback_error (and leave it); the output takes no more.
	void failOutput(Output &out)
	{
		std::vector<std::shared_ptr<Voice>> left;
		{
			std::lock_guard<std::mutex> lock(out.m);
			out.closing = true;
			left.swap(out.voices);
		}
		for (const auto &v : left) {
			finish(*v, kSoundPlayback);
			v->stop = true;
			v->room.notify_all();
		}
	}

	bool isDown()
	{
		std::lock_guard<std::mutex> lock(m);
		return down;
	}

	// One device's mixing thread.
	void runOutput(std::shared_ptr<Output> out)
	{
		ComScope com;
		DWORD task = 0;
		HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Audio", &task);
		WasapiOut wasapi;
		HRESULT hr = com.ok ? wasapi.open(out->endpoint) : CO_E_NOTINITIALIZED;
		if (FAILED(hr) && deviceGone(hr)) {
			const std::string def = defaultRenderEndpoint(false);
			if (!def.empty()) {
				hr = wasapi.open(def);
			}
		}
		if (FAILED(hr)) {
			logOnce("the output device could not be opened (" + hrText(hr) + ")");
			failOutput(*out);
		} else {
			mix(*out, wasapi);
		}
		wasapi.close();
		{
			std::lock_guard<std::mutex> lock(m);
			outputs.erase(std::remove(outputs.begin(), outputs.end(), out), outputs.end());
		}
		failOutput(*out); // anything that slipped in while closing
		if (mmcss) {
			AvRevertMmThreadCharacteristics(mmcss);
		}
	}

	void mix(Output &out, WasapiOut &wasapi)
	{
		std::vector<float> buffer;
		auto idleSince = Clock::now();
		bool lostOnce = false;
		for (;;) {
			HANDLE waits[2] = {wasapi.event(), out.wake};
			WaitForMultipleObjects(2, waits, FALSE, 100);
			if (isDown()) {
				return;
			}
			std::vector<std::shared_ptr<Voice>> voices;
			{
				std::lock_guard<std::mutex> lock(out.m);
				out.voices.erase(
					std::remove_if(out.voices.begin(), out.voices.end(),
						       [](const std::shared_ptr<Voice> &v) { return v->stop.load(); }),
					out.voices.end());
				voices = out.voices;
				if (voices.empty()) {
					if (Clock::now() - idleSince > kIdle) {
						out.closing = true;
						return;
					}
				} else {
					idleSince = Clock::now();
				}
			}

			UINT32 frames = 0;
			HRESULT hr = wasapi.writable(frames);
			std::vector<std::shared_ptr<Voice>> done;
			if (SUCCEEDED(hr) && frames > 0) {
				buffer.assign((std::size_t)frames * 2, 0.0f);
				for (const auto &v : voices) {
					bool first = false, finished = false;
					std::string fail;
					{
						std::lock_guard<std::mutex> lock(v->m);
						const std::size_t take = std::min<std::size_t>(frames, v->buffered());
						if (take) {
							mixAdd(buffer.data(), v->buf.data() + v->head, take * 2,
							       v->volume);
							v->head += take * 2;
							if (v->head >= 65536 && v->head * 2 >= v->buf.size()) {
								v->buf.erase(v->buf.begin(),
									     v->buf.begin() + (std::ptrdiff_t)v->head);
								v->head = 0;
							}
							first = !v->started;
							v->started = true;
						}
						fail = v->fail;
						finished = v->eof && v->buffered() == 0;
					}
					v->room.notify_all();
					if (first) {
						started(*v);
					}
					if (!fail.empty()) {
						finish(*v, fail);
						done.push_back(v);
					} else if (finished) {
						finish(*v, "");
						done.push_back(v);
					}
				}
				clampSamples(buffer.data(), buffer.size());
				hr = wasapi.write(buffer.data(), frames);
			}
			if (!done.empty()) {
				std::lock_guard<std::mutex> lock(out.m);
				for (const auto &v : done) {
					out.voices.erase(std::remove(out.voices.begin(), out.voices.end(), v),
							 out.voices.end());
				}
			}
			if (SUCCEEDED(hr)) {
				continue;
			}
			if (deviceGone(hr) && !lostOnce) {
				// Unplugged or disabled mid-sound: carry on on the default device; each sound playing says
				// playback_error once.
				lostOnce = true;
				blog(LOG_INFO,
				     "[certifried-bridge] sound: the output device went away; playing on the default "
				     "device");
				for (const auto &v : voices) {
					finish(*v, kSoundPlayback);
				}
				wasapi.close();
				const std::string def = defaultRenderEndpoint(false);
				hr = def.empty() ? AUDCLNT_E_DEVICE_INVALIDATED : wasapi.open(def);
				if (SUCCEEDED(hr)) {
					continue;
				}
			}
			logOnce("the output device stopped (" + hrText(hr) + ")");
			failOutput(out);
			return;
		}
	}

	// One sound: fetch, decode, hand to its device, keep decoding until done.
	void runSound(std::shared_ptr<Voice> v, SoundPlay p, SoundSource kind, std::string path)
	{
		ComScope com;
		SoundDecoder decoder([v]() { return v->stop.load(); });
		std::string reason;
		bool ok = false;
		if (kind == SoundSource::Engine) {
			std::vector<unsigned char> bytes = fetchEngineSound(path, *v, reason);
			ok = !bytes.empty() && decoder.openMemory(std::move(bytes), reason);
			if (!ok && reason.empty() && !v->stop.load()) {
				reason = kSoundMissing; // an empty file
			}
		} else {
			ok = decoder.openRemote(p.src, reason);
		}
		if (!ok) {
			if (!reason.empty()) {
				finish(*v, reason);
			}
			return;
		}

		std::vector<float> chunk;
		SoundDecoder::Step step = SoundDecoder::Step::Audio;
		while (chunk.size() < kStartFrames * 2 && step == SoundDecoder::Step::Audio) {
			step = decoder.next(chunk, reason);
		}
		if (step == SoundDecoder::Step::Failed) {
			if (!reason.empty()) {
				finish(*v, reason);
			}
			return;
		}
		if (chunk.empty()) {
			finish(*v, kSoundDecode); // no audio in it at all
			return;
		}
		decoded++;
		{
			std::lock_guard<std::mutex> lock(v->m);
			v->buf.swap(chunk);
			v->eof = step == SoundDecoder::Step::End;
		}
		const std::string endpoint = endpointOf(p.sinkId, p.sinkLabel);
		if (endpoint.empty()) {
			logOnce("there is no audio output device");
			finish(*v, kSoundPlayback);
			return;
		}
		if (!attach(v, endpoint)) {
			return;
		}
		while (step == SoundDecoder::Step::Audio) {
			{
				std::unique_lock<std::mutex> lock(v->m);
				v->room.wait_for(lock, std::chrono::milliseconds(100),
						 [&] { return v->buffered() < kAheadFrames || v->stop.load(); });
				if (v->buffered() >= kAheadFrames && !v->stop.load()) {
					continue;
				}
			}
			if (v->stop.load()) {
				return;
			}
			chunk.clear();
			step = decoder.next(chunk, reason);
			std::lock_guard<std::mutex> lock(v->m);
			v->buf.insert(v->buf.end(), chunk.begin(), chunk.end());
			if (step == SoundDecoder::Step::End) {
				v->eof = true;
			} else if (step == SoundDecoder::Step::Failed) {
				if (reason.empty()) {
					return; // stopped
				}
				v->fail = reason; // said by the mixer, after sound.started
			}
		}
	}

	void playTone(ToneKind kind, const std::string &sinkId, const std::string &sinkLabel)
	{
		ComScope com;
		auto v = std::make_shared<Voice>("", 1.0f);
		const std::vector<float> mono = renderTone(kind, kOutRate);
		v->buf.resize(mono.size() * 2);
		for (std::size_t i = 0; i < mono.size(); ++i) {
			v->buf[i * 2] = v->buf[i * 2 + 1] = mono[i];
		}
		v->eof = true;
		const std::string endpoint = endpointOf(sinkId, sinkLabel);
		if (!endpoint.empty()) {
			attach(v, endpoint);
		}
	}

	// Stops voices with no event (the engine went away, or the app quits).
	void silence(std::vector<std::shared_ptr<Voice>> voices)
	{
		{
			std::lock_guard<std::mutex> lock(
				emitMutex); // after this, no event for them (started() checks under it)
			for (const auto &v : voices) {
				v->terminal = true;
				v->stop = true;
			}
		}
		for (const auto &v : voices) {
			v->room.notify_all();
		}
	}
};

SoundPlayer::SoundPlayer(Callbacks callbacks) : core_(std::make_shared<SoundCore>(std::move(callbacks))) {}

SoundPlayer::~SoundPlayer()
{
	shutdown();
}

void SoundPlayer::engineReady(int port, const std::string &token)
{
	std::lock_guard<std::mutex> lock(core_->m);
	core_->port = port;
	core_->token = token;
	core_->session.clear();
}

void SoundPlayer::engineGone()
{
	std::vector<std::shared_ptr<Voice>> voices;
	{
		std::lock_guard<std::mutex> lock(core_->m);
		core_->port = 0;
		core_->token.clear();
		core_->session.clear();
		for (auto &kv : core_->sounds) {
			voices.push_back(kv.second);
		}
		core_->sounds.clear();
	}
	core_->silence(std::move(voices));
}

void SoundPlayer::play(const SoundPlay &sound)
{
	SoundCore &c = *core_;
	std::shared_ptr<Voice> v;
	std::shared_ptr<Voice> replaced;
	SoundSource kind = SoundSource::Refused;
	std::string path;
	bool full = false;
	{
		std::lock_guard<std::mutex> lock(c.m);
		if (c.down) {
			return;
		}
		for (auto it = c.sounds.begin(); it != c.sounds.end();) {
			it = it->second->terminal.load() ? c.sounds.erase(it) : std::next(it);
		}
		const auto same = c.sounds.find(sound.id);
		if (same != c.sounds.end()) {
			replaced = same->second; // the engine's ids are unique per run; a repeat replaces the old sound
			c.sounds.erase(same);
		}
		full = c.sounds.size() >= kMaxSounds;
		kind = classifySoundSource(sound.src, c.port);
		path = enginePath(sound.src, c.port);
		v = std::make_shared<Voice>(sound.id, sound.volume);
		if (!full && kind != SoundSource::Refused) {
			c.sounds[sound.id] = v;
		}
	}
	if (replaced) {
		c.silence({replaced});
	}
	if (full) {
		c.logOnce("more than 16 sounds at once; the newest is not played");
		c.finish(*v, kSoundPlayback);
		return;
	}
	if (kind == SoundSource::Refused) {
		c.logOnce("a sound address the app does not play (only https:// and Studio's own sounds)");
		c.finish(*v, kSoundMissing);
		return;
	}
	auto self = core_;
	if (!c.spawn([self, v, sound, kind, path]() { self->runSound(v, sound, kind, path); })) {
		c.finish(*v, kSoundPlayback);
	}
}

void SoundPlayer::stop(const std::optional<std::string> &id)
{
	std::vector<std::shared_ptr<Voice>> voices;
	{
		std::lock_guard<std::mutex> lock(core_->m);
		if (id) {
			const auto it = core_->sounds.find(*id);
			if (it != core_->sounds.end()) {
				voices.push_back(it->second);
				core_->sounds.erase(it);
			}
		} else {
			for (auto &kv : core_->sounds) {
				voices.push_back(kv.second);
			}
			core_->sounds.clear();
		}
	}
	for (const auto &v : voices) {
		// audio.js: a sound stopped while playing (or loading) says ended. One that already said error (its device
		// went away) is only silenced.
		core_->finish(*v, "");
		v->stop = true;
		v->room.notify_all();
	}
}

void SoundPlayer::tone(ToneKind kind, const std::string &sinkId, const std::string &sinkLabel)
{
	auto self = core_;
	core_->spawn([self, kind, sinkId, sinkLabel]() { self->playTone(kind, sinkId, sinkLabel); });
}

void SoundPlayer::devices(Reply reply)
{
	if (!core_->spawn([reply]() {
		    ComScope com;
		    reply.ok(deviceList(activeRenderEndpoints()));
	    })) {
		reply.ok(deviceList({}));
	}
}

void SoundPlayer::shutdown()
{
	SoundCore &c = *core_;
	{
		std::lock_guard<std::mutex> lock(c.emitMutex);
		c.emitOff = true;
	}
	std::vector<std::shared_ptr<Voice>> voices;
	std::vector<std::shared_ptr<Output>> outputs;
	std::unique_lock<std::mutex> lock(c.m);
	if (c.down) {
		return;
	}
	c.down = true;
	for (auto &kv : c.sounds) {
		voices.push_back(kv.second);
	}
	c.sounds.clear();
	outputs = c.outputs;
	lock.unlock();
	c.silence(std::move(voices));
	for (const auto &o : outputs) {
		std::vector<std::shared_ptr<Voice>> playing;
		{
			std::lock_guard<std::mutex> olock(o->m);
			playing = o->voices;
		}
		c.silence(std::move(playing));
		SetEvent(o->wake);
	}
	lock.lock();
	if (!c.threadsDone.wait_for(lock, kShutdownWait, [&] { return c.threads == 0; })) {
		blog(LOG_WARNING, "[certifried-bridge] sound: %d sound threads were still busy at exit", c.threads);
	}
}

int SoundPlayer::decodedSounds() const
{
	return core_->decoded.load();
}

void addSoundMethods(HostMethods &methods, SoundPlayer &player)
{
	methods.add("sound.devices", [&player](const json &, Reply reply) { player.devices(reply); });
	methods.add("sound.play", [&player](const json &params, Reply reply) {
		SoundPlay sound;
		const std::string why = parseSoundPlay(params, sound);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		reply.ok(json::object()); // accepted; the rest comes as sound.started / ended / error
		player.play(sound);
	});
	methods.add("sound.stop", [&player](const json &params, Reply reply) {
		std::optional<std::string> id;
		const std::string why = parseSoundStop(params, id);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		reply.ok(json::object());
		player.stop(id);
	});
	methods.add("sound.tone", [&player](const json &params, Reply reply) {
		ToneKind kind;
		std::string sinkId, sinkLabel;
		const std::string why = parseSoundTone(params, kind, sinkId, sinkLabel);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		reply.ok(json::object());
		player.tone(kind, sinkId, sinkLabel);
	});
}

} // namespace cf
