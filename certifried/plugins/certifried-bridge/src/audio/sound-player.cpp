#include "audio/sound-player.hpp"

#include "audio/sound-decoder.hpp"
#include "audio/sound-fetch.hpp"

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

constexpr std::size_t kAheadFrames = kOutRate * 2;  // a sound's decoder stays at most 2 s ahead
constexpr std::size_t kStartFrames = kOutRate / 10; // 100 ms decoded before a sound joins its device
// A sound's decoded audio never holds more than this (2 s ahead, plus one decode step, plus the first 100 ms): what
// each sound takes from the budget for it.
constexpr std::size_t kPcmAllowance =
	(kAheadFrames + kStartFrames + (std::size_t)kMaxDecodeStepFrames) * 2 * sizeof(float);
constexpr auto kIdle = std::chrono::seconds(1); // a silent device is let go after this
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
	bool started = false; // set by the mixer when it first takes samples
	BudgetHold pcm;       // the budget share of buf

	std::atomic<bool> stop{false};     // stop now, say nothing more
	std::atomic<bool> terminal{false}; // ended or error was said (or nothing is to be said)
	std::atomic<bool> attached{false}; // handed to a device's mixer
	std::atomic<bool> gone{false};     // out of every mixer, its audio freed: nothing of it plays any more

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
	HANDLE wake = nullptr;
	std::mutex m;
	std::string endpoint; // the device it plays on now (the default one after a fallback); under m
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

SoundPlayer::Platform SoundPlayer::windowsPlatform()
{
	Platform p;
	p.endpoints = activeRenderEndpoints;
	p.defaultEndpoint = defaultRenderEndpoint;
	p.makeOutput = []() -> std::unique_ptr<OutputStream> {
		return std::make_unique<WasapiOut>();
	};
	p.deviceGone = deviceGone;
	return p;
}

struct SoundCore : std::enable_shared_from_this<SoundCore> {
	SoundCore(SoundPlayer::Callbacks callbacks, SoundPlayer::Platform p)
		: cb(std::move(callbacks)),
		  platform(std::move(p)),
		  budget(std::make_shared<SoundBudget>(platform.budgetBytes))
	{
	}

	SoundPlayer::Callbacks cb;
	const SoundPlayer::Platform platform;
	const std::shared_ptr<SoundBudget> budget;

	// Events and log lines: never after shutdown (the event callback writes to the engine link, which goes away after
	// it; the app's log may be gone too).
	std::mutex emitMutex;
	bool emitOff = false;

	std::mutex m;
	bool down = false;
	// By id. An entry stays while anything of the sound can still play, so stop / engineGone always reach it: it is
	// pruned only once it said ended/error AND it was stopped or has played out (gone).
	std::map<std::string, std::shared_ptr<Voice>> sounds;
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

	void log(const std::string &line)
	{
		std::lock_guard<std::mutex> lock(emitMutex);
		if (emitOff || !cb.log) {
			return;
		}
		try {
			cb.log(line);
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
		log(line);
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
			log("a sound could not play (" + reason + ")");
		}
	}

	// Nothing of the voice plays any more: its audio and its budget share are given back.
	static void retire(Voice &v)
	{
		{
			std::lock_guard<std::mutex> lock(v.m);
			std::vector<float>().swap(v.buf);
			v.head = 0;
			v.pcm.release();
			v.gone =
				true; // under the lock: the decoder checks it there before it appends (no unbudgeted chunk)
		}
		v.room.notify_all();
	}

	// Stops voices with no event.
	void silence(const std::vector<std::shared_ptr<Voice>> &voices)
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

	// Every sound (not tone) that may still play: the ones by id, and any on a device's mixer. With m held.
	std::vector<std::shared_ptr<Voice>> allSoundsLocked()
	{
		std::vector<std::shared_ptr<Voice>> all;
		for (auto &kv : sounds) {
			all.push_back(kv.second);
		}
		for (const auto &o : outputs) {
			std::lock_guard<std::mutex> olock(o->m);
			for (const auto &v : o->voices) {
				if (!v->id.empty() && std::find(all.begin(), all.end(), v) == all.end()) {
					all.push_back(v);
				}
			}
		}
		return all;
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
					self->log("a sound thread failed");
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
		const LoopbackResponse r = loopbackGet(enginePort, "/auth?t=" + tok, "", false, 0, nullptr, never);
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

	void overBudget()
	{
		logOnce("the sounds' memory budget (" + std::to_string(platform.budgetBytes / (1024 * 1024)) +
			" MiB) is used up; a sound was not played");
	}

	// A sound's bytes from the engine's /sounds/, their budget share in `hold`. Empty with `reason` set (or "" when
	// stopped).
	std::vector<unsigned char> fetchEngineSound(const std::string &path, Voice &v, BudgetHold &hold,
						    std::string &reason)
	{
		std::string failed;
		for (int attempt = 0; attempt < 2; ++attempt) {
			int enginePort = 0;
			const std::string s = sessionFor(failed, enginePort);
			if (s.empty()) {
				reason = v.stop.load() ? "" : kSoundNetwork;
				return {};
			}
			LoopbackResponse r = loopbackGet(
				enginePort, path, "cf_t_" + std::to_string(enginePort) + "=" + s, true,
				platform.maxFileBytes, [&hold](std::size_t total) { return hold.holdTotal(total); },
				v.stop);
			switch (r.result) {
			case LoopbackResponse::Result::Aborted:
				reason = "";
				return {};
			case LoopbackResponse::Result::Failed:
				reason = kSoundNetwork;
				return {};
			case LoopbackResponse::Result::TooLarge:
				logOnce("a sound file over " + std::to_string(platform.maxFileBytes / (1024 * 1024)) +
					" MiB is not played");
				reason = kSoundMissing;
				return {};
			case LoopbackResponse::Result::OverBudget:
				overBudget();
				reason = kSoundMissing;
				return {};
			case LoopbackResponse::Result::Ok:
				break;
			}
			if (r.status == 200) {
				hold.holdTotal(r.body.capacity()); // what is allocated, never more than was allowed
				return std::move(r.body);
			}
			hold.release();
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
		const EndpointChoice choice = pickEndpoint(platform.endpoints(), sinkId, sinkLabel);
		if (choice.fellBack) {
			logOnce("the chosen output device is not plugged in; using the default device");
		}
		switch (choice.role) {
		case EndpointChoice::Role::Device:
			return choice.id;
		case EndpointChoice::Role::Communications:
			return platform.defaultEndpoint(true);
		case EndpointChoice::Role::Console:
		default:
			return platform.defaultEndpoint(false);
		}
	}

	// Hands a voice to the mixer of its endpoint (made when needed). False when shutting down.
	bool attach(const std::shared_ptr<Voice> &v, const std::string &endpoint)
	{
		std::shared_ptr<Output> out;
		{
			std::lock_guard<std::mutex> lock(m);
			if (down || v->stop.load()) {
				return false;
			}
			for (const auto &o : outputs) {
				std::lock_guard<std::mutex> olock(o->m);
				if (o->endpoint == endpoint && !o->closing) {
					o->voices.push_back(v);
					v->attached = true;
					SetEvent(o->wake);
					return true;
				}
			}
			out = std::make_shared<Output>(endpoint);
			if (!out->wake) {
				return false;
			}
			outputs.push_back(out);
			try {
				out->voices.push_back(v);
			} catch (...) {
				outputs.pop_back(); // nothing attached: the sound's own thread ends it (runSound)
				throw;
			}
			v->attached = true;
		}
		auto self = shared_from_this();
		if (!spawn([self, out]() { self->runOutput(out); })) {
			std::lock_guard<std::mutex> lock(m);
			outputs.erase(std::remove(outputs.begin(), outputs.end(), out), outputs.end());
			v->attached = false;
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
			retire(*v);
		}
	}

	bool isDown()
	{
		std::lock_guard<std::mutex> lock(m);
		return down;
	}

	// Opens the stream on `endpoint`, or (that device is gone) on the default device; the output then names the device
	// it really plays on, so sounds for the picked device, once it is back, get a stream of their own.
	HRESULT openOn(Output &out, OutputStream &stream, const std::string &endpoint)
	{
		HRESULT hr = stream.open(endpoint);
		if (FAILED(hr) && platform.deviceGone(hr)) {
			const std::string def = platform.defaultEndpoint(false);
			if (!def.empty()) {
				hr = stream.open(def);
				if (SUCCEEDED(hr)) {
					std::lock_guard<std::mutex> lock(out.m);
					out.endpoint = def;
				}
			}
		}
		return hr;
	}

	// One device's mixing thread.
	// Whatever happens in it (a throw included), the output leaves the list and its sounds end with playback_error
	// and give their memory back, so a later sound opens a fresh output.
	void runOutput(std::shared_ptr<Output> out)
	{
		ComScope com;
		DWORD task = 0;
		HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Audio", &task);
		try {
			playOutput(*out, com.ok);
		} catch (...) {
			log("a sound device's mixer failed");
		}
		{
			std::lock_guard<std::mutex> lock(m);
			outputs.erase(std::remove(outputs.begin(), outputs.end(), out), outputs.end());
		}
		failOutput(*out); // its sounds, and anything that slipped in while closing
		if (mmcss) {
			AvRevertMmThreadCharacteristics(mmcss);
		}
	}

	void playOutput(Output &out, bool comOk)
	{
		std::unique_ptr<OutputStream> stream = platform.makeOutput();
		std::string endpoint;
		{
			std::lock_guard<std::mutex> lock(out.m);
			endpoint = out.endpoint;
		}
		const HRESULT hr = !stream ? E_FAIL : comOk ? openOn(out, *stream, endpoint) : CO_E_NOTINITIALIZED;
		if (FAILED(hr)) {
			logOnce("the output device could not be opened (" + hrText(hr) + ")");
			failOutput(out);
		} else {
			mix(out, *stream);
		}
		if (stream) {
			stream->close();
		}
	}

	void mix(Output &out, OutputStream &stream)
	{
		std::vector<float> buffer;
		auto idleSince = Clock::now();
		// Device losses: each moves the stream to the default device. More than kMaxLosses within kLossWindow (the
		// default device failing again and again) ends the output's sounds instead.
		constexpr int kMaxLosses = 3;
		constexpr auto kLossWindow = std::chrono::seconds(10);
		int losses = 0;
		auto firstLoss = Clock::now();
		for (;;) {
			HANDLE waits[2] = {stream.event(), out.wake};
			if (waits[0]) {
				WaitForMultipleObjects(2, waits, FALSE, 100);
			} else {
				WaitForSingleObject(out.wake, 100);
			}
			if (isDown()) {
				return;
			}
			std::vector<std::shared_ptr<Voice>> voices, dropped;
			{
				std::lock_guard<std::mutex> lock(out.m);
				for (auto it = out.voices.begin(); it != out.voices.end();) {
					if ((*it)->stop.load()) {
						dropped.push_back(*it);
						it = out.voices.erase(it);
					} else {
						++it;
					}
				}
				voices = out.voices;
				if (voices.empty()) {
					if (Clock::now() - idleSince > kIdle) {
						out.closing = true;
					}
				} else {
					idleSince = Clock::now();
				}
			}
			for (const auto &v : dropped) {
				retire(*v);
			}
			{
				std::lock_guard<std::mutex> lock(out.m);
				if (out.closing) {
					return;
				}
			}

			UINT32 frames = 0;
			HRESULT hr = stream.writable(frames);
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
				hr = stream.write(buffer.data(), frames);
			}
			if (!done.empty()) {
				{
					std::lock_guard<std::mutex> lock(out.m);
					for (const auto &v : done) {
						out.voices.erase(std::remove(out.voices.begin(), out.voices.end(), v),
								 out.voices.end());
					}
				}
				for (const auto &v : done) {
					retire(*v);
				}
			}
			if (SUCCEEDED(hr)) {
				continue;
			}
			if (platform.deviceGone(hr)) {
				if (losses == 0 || Clock::now() - firstLoss > kLossWindow) {
					losses = 0;
					firstLoss = Clock::now();
				}
				++losses;
			}
			if (platform.deviceGone(hr) && losses <= kMaxLosses) {
				// Unplugged or disabled mid-sound: carry on on the default device; each sound playing says
				// playback_error once (and can still be stopped). A sound that already said it (an earlier loss)
				// says nothing more.
				log("the output device went away; playing on the default device");
				for (const auto &v : voices) {
					finish(*v, kSoundPlayback);
				}
				stream.close();
				const std::string def = platform.defaultEndpoint(false);
				hr = def.empty() ? AUDCLNT_E_DEVICE_INVALIDATED : stream.open(def);
				if (SUCCEEDED(hr)) {
					std::lock_guard<std::mutex> lock(out.m);
					out.endpoint = def; // the picked device, when back, gets a stream of its own
					continue;
				}
			}
			logOnce("the output device stopped (" + hrText(hr) + ")");
			failOutput(out);
			return;
		}
	}

	void checkpoint(const char *stage)
	{
		if (cb.checkpoint) {
			cb.checkpoint(stage);
		}
	}

	// One sound: fetch, decode, hand to its device, keep decoding until done. Whatever happens (a throw included), the
	// sound gets its one end and gives back what it holds.
	void runSound(std::shared_ptr<Voice> v, SoundPlay p, SoundSource kind, std::string path)
	{
		try {
			playSound(v, p, kind, path);
		} catch (...) {
			bool playing = false;
			{
				std::lock_guard<std::mutex> lock(v->m);
				playing = v->started;
			}
			log("a sound failed inside the app");
			finish(*v, playing ? kSoundPlayback : kSoundDecode);
			v->stop = true;
			v->room.notify_all();
		}
		if (!v->attached.load()) {
			retire(*v);
		}
	}

	void playSound(const std::shared_ptr<Voice> &v, const SoundPlay &p, SoundSource kind, const std::string &path)
	{
		ComScope com;
		BudgetHold file(budget); // declared before the decoder: freed after it, with the bytes it reads
		SoundDecoder decoder([v]() { return v->stop.load(); });
		std::string reason;
		bool ok = false;
		if (kind == SoundSource::Engine) {
			std::vector<unsigned char> bytes = fetchEngineSound(path, *v, file, reason);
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
		{
			std::lock_guard<std::mutex> lock(v->m);
			v->pcm = BudgetHold(budget);
			if (!v->pcm.holdTotal(kPcmAllowance)) {
				ok = false;
			}
		}
		if (!ok) {
			overBudget();
			finish(*v, kSoundMissing);
			return;
		}
		checkpoint("opened");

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
		bool told = false;
		while (step == SoundDecoder::Step::Audio) {
			{
				std::unique_lock<std::mutex> lock(v->m);
				v->room.wait_for(lock, std::chrono::milliseconds(100),
						 [&] { return v->buffered() < kAheadFrames || v->stop.load(); });
				if (!told && v->started) {
					told = true;
					lock.unlock();
					checkpoint("playing");
					continue;
				}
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
			if (v->gone.load()) {
				return; // retired meanwhile (its device failed): keep nothing
			}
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
		if (endpoint.empty() || !attach(v, endpoint)) {
			retire(*v);
		}
	}
};

SoundPlayer::SoundPlayer(Callbacks callbacks, Platform platform)
	: core_(std::make_shared<SoundCore>(std::move(callbacks), std::move(platform)))
{
}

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
		voices = core_->allSoundsLocked();
		core_->sounds.clear();
	}
	core_->silence(voices);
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
			const Voice &s = *it->second;
			it = s.terminal.load() && (s.stop.load() || s.gone.load()) ? c.sounds.erase(it) : std::next(it);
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
			voices = core_->allSoundsLocked();
			core_->sounds.clear();
		}
	}
	for (const auto &v : voices) {
		// audio.js: a sound stopped while playing (or loading) says ended. One that already said error (its device
		// went away and it carries on on the default device) is only silenced.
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
	auto self = core_;
	if (!core_->spawn([self, reply]() {
		    ComScope com;
		    reply.ok(deviceList(self->platform.endpoints()));
	    })) {
		reply.ok(deviceList({}));
	}
}

void SoundPlayer::shutdown()
{
	SoundCore &c = *core_;
	{
		std::lock_guard<std::mutex> lock(c.emitMutex);
		c.emitOff = true; // no event and no log line from here on
	}
	std::vector<std::shared_ptr<Voice>> voices;
	std::vector<std::shared_ptr<Output>> outputs;
	std::unique_lock<std::mutex> lock(c.m);
	if (c.down) {
		return;
	}
	c.down = true;
	voices = c.allSoundsLocked();
	c.sounds.clear();
	outputs = c.outputs;
	lock.unlock();
	c.silence(voices);
	for (const auto &o : outputs) {
		std::vector<std::shared_ptr<Voice>> playing;
		{
			std::lock_guard<std::mutex> olock(o->m);
			playing = o->voices;
		}
		c.silence(playing);
		SetEvent(o->wake);
	}
	lock.lock();
	c.threadsDone.wait_for(lock, kShutdownWait, [&] { return c.threads == 0; });
}

int SoundPlayer::decodedSounds() const
{
	return core_->decoded.load();
}

std::size_t SoundPlayer::budgetUsed() const
{
	return core_->budget->used();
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
