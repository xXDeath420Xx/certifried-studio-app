#include "audio/mic-tap.hpp"

#include "audio/mic-rules.hpp"
#include "audio/resampler.hpp"

#include <obs.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace cf {

using nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {

constexpr auto kRetry = std::chrono::seconds(2); // audio.js retries a lost microphone every 2 s
constexpr auto kPoll = std::chrono::milliseconds(10);
constexpr const char *kMissing = "source_missing";
constexpr const char *kLost = "DeviceLost";

MicCandidate candidateOf(obs_source_t *s, int channel)
{
	MicCandidate c;
	const char *name = obs_source_get_name(s);
	const char *kind = obs_source_get_unversioned_id(s);
	const uint32_t flags = obs_source_get_output_flags(s);
	c.name = name ? name : "";
	c.kind = kind ? kind : "";
	c.audio = (flags & OBS_SOURCE_AUDIO) != 0;
	c.composite = (flags & OBS_SOURCE_COMPOSITE) != 0;
	c.channel = channel;
	return c;
}

bool addSceneItem(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto *list = static_cast<std::vector<MicCandidate> *>(param);
	obs_source_t *s = obs_sceneitem_get_source(item);
	if (s && !obs_source_removed(s)) {
		list->push_back(candidateOf(s, 0));
	}
	if (obs_sceneitem_is_group(item)) {
		if (obs_scene_t *group = obs_sceneitem_group_get_scene(item)) {
			obs_scene_enum_items(group, addSceneItem, param);
		}
	}
	return true;
}

bool addScene(void *param, obs_source_t *scene)
{
	if (obs_scene_t *s = obs_scene_from_source(scene)) {
		obs_scene_enum_items(s, addSceneItem, param);
	}
	return true;
}

// The global audio channels 1-6, then every scene's sources (any thread: libobs locks its lists).
std::vector<MicCandidate> candidates()
{
	std::vector<MicCandidate> list;
	for (int ch = 1; ch <= 6; ++ch) {
		if (obs_source_t *s = obs_get_output_source((uint32_t)ch)) {
			if (!obs_source_removed(s)) {
				list.push_back(candidateOf(s, ch));
			}
			obs_source_release(s);
		}
	}
	obs_enum_scenes(addScene, &list);
	return list;
}

// A strong reference to the source with this name, if the tap can listen to it.
obs_source_t *tappableByName(const std::string &name)
{
	if (name.empty()) {
		return nullptr;
	}
	obs_source_t *s = obs_get_source_by_name(name.c_str());
	if (s && (obs_source_removed(s) || !tappable(candidateOf(s, 0)))) {
		obs_source_release(s);
		s = nullptr;
	}
	return s;
}

// mic.start's choice for a deviceId: the source with that name (a source really named "default" is used by its
// name), else, for the names that mean "no particular source", the Mic/Aux rule. A strong reference, or null.
obs_source_t *resolveDeviceId(const std::string &deviceId, bool &byDefault)
{
	byDefault = false;
	if (obs_source_t *s = tappableByName(deviceId)) {
		return s;
	}
	if (!isDefaultMicName(deviceId)) {
		return nullptr;
	}
	byDefault = true;
	return tappableByName(pickDefaultMic(candidates()));
}

// Name, kind and own settings of a source (wake.json's endpoint, wake/wake-config.hpp). Qt thread only: the settings
// object's JSON text is a shared cache that obs_data_get_json frees and replaces (libobs/obs-data.c), and the
// frontend's properties dialog uses the same object there.
MicSourceInfo infoOf(obs_source_t *s)
{
	MicSourceInfo info;
	const char *name = obs_source_get_name(s);
	const char *kind = obs_source_get_unversioned_id(s);
	info.name = name ? name : "";
	info.kind = kind ? kind : "";
	if (obs_data_t *data = obs_source_get_settings(s)) {
		const char *text = obs_data_get_json(data);
		if (text) {
			json parsed = json::parse(text, nullptr, false);
			if (parsed.is_object()) {
				info.settings = std::move(parsed);
			}
		}
		obs_data_release(data);
	}
	return info;
}

} // namespace

struct MicTap::Impl {
	struct Cmd {
		enum Kind { Start, Stop, Detach, Changed, Renamed, Gone, Quit } kind;
		std::string name;
		obs_source_t *source = nullptr; // identity only: never used to reach the source
		std::uint64_t seq = 0;
	};

	explicit Impl(Callbacks cb) : callbacks(std::move(cb)) {}

	Callbacks callbacks;

	// Shared with OBS's audio callback (lock-free).
	SampleRing ring;
	std::atomic<obs_source_t *> attached{nullptr};
	std::atomic<int> channels{2};

	// Commands from the Qt thread and from libobs's signals.
	std::mutex mutex;
	std::condition_variable wake;
	std::condition_variable doneCv;
	std::deque<Cmd> queue;
	std::uint64_t nextSeq = 0;
	std::uint64_t doneSeq = 0;
	bool shutDown = false;
	std::thread worker;

	// The worker's own state.
	obs_weak_source_t *weak = nullptr;
	std::string attachedName;
	bool attachedByDefault = false; // attached through the "no particular source" rule
	bool wanting = false;
	std::string want;
	std::unique_ptr<Resampler> resampler;
	MicWatch watch;
	std::string lastState, lastReason;
	Clock::time_point nextRetry{};
	std::uint64_t droppedLogged = 0;

	std::uint64_t post(Cmd cmd)
	{
		std::lock_guard<std::mutex> lock(mutex);
		const std::uint64_t seq = ++nextSeq;
		cmd.seq = seq;
		queue.push_back(std::move(cmd));
		wake.notify_one();
		return seq;
	}

	void waitDone(std::uint64_t seq)
	{
		// The worker never waits on anything but OBS's audio_cb_mutex, which a callback holds only to copy; the limit
		// only guards against a worker that is gone.
		std::unique_lock<std::mutex> lock(mutex);
		doneCv.wait_for(lock, std::chrono::seconds(5), [&] { return doneSeq >= seq; });
	}

	void say(const std::string &state, const std::string &reason)
	{
		lastState = state;
		lastReason = reason;
		if (state == "on") {
			blog(LOG_INFO, "[certifried-bridge] voice: listening to the OBS source '%s'",
			     attachedName.c_str());
		} else if (!reason.empty()) {
			blog(LOG_INFO, "[certifried-bridge] voice: mic %s (%s)", state.c_str(), reason.c_str());
		}
		try {
			if (callbacks.state) {
				callbacks.state(state, reason);
			}
		} catch (...) {
		}
	}

	// The source the current request means, or null.
	obs_source_t *resolve(bool &byDefault) { return resolveDeviceId(want, byDefault); }

	void attach(obs_source_t *s, bool byDefault)
	{
		audio_t *audio = obs_get_audio();
		const int rate = audio ? (int)audio_output_get_sample_rate(audio) : 48000;
		int ch = audio ? (int)audio_output_get_channels(audio) : 2;
		ch = std::max(1, std::min(ch, (int)MAX_AUDIO_CHANNELS));
		if (!resampler || resampler->inRate() != rate || resampler->channels() != ch) {
			resampler = std::make_unique<Resampler>(rate, ch);
		} else {
			resampler->reset();
		}
		channels.store(ch, std::memory_order_relaxed);
		ring.discard();
		watch.reset();
		const char *name = obs_source_get_name(s);
		attachedName = name ? name : "";
		attachedByDefault = byDefault;
		weak = obs_source_get_weak_source(s);
		attached.store(s, std::memory_order_release);
		obs_source_add_audio_capture_callback(s, onAudio, this);
	}

	void detachNow()
	{
		attached.store(nullptr, std::memory_order_release);
		if (weak) {
			// After the removal returns, OBS is no longer inside our callback for this source (audio_cb_mutex).
			if (obs_source_t *s = obs_weak_source_get_source(weak)) {
				obs_source_remove_audio_capture_callback(s, onAudio, this);
				// May be the last reference: its source_destroy signal only posts a command, never waits.
				obs_source_release(s);
			}
			obs_weak_source_release(weak);
			weak = nullptr;
		}
		attachedName.clear();
		attachedByDefault = false;
	}

	// The source the tap now listens to, by name (wake-to-open: the Qt thread reads its settings and writes its
	// Windows endpoint to wake.json). Nothing of the source but its name is read here.
	void report()
	{
		try {
			if (callbacks.attached && !attachedName.empty()) {
				callbacks.attached(attachedName);
			}
		} catch (...) {
		}
	}

	// Attaches when the wanted source exists; otherwise says source_missing (once).
	void tryAttach(bool force)
	{
		bool byDefault = false;
		if (obs_source_t *s = resolve(byDefault)) {
			attach(s, byDefault);
			report();
			obs_source_release(s);
			say("on", "");
		} else if (force || lastState != "off" || lastReason != kMissing) {
			say("off", kMissing);
		}
		nextRetry = Clock::now() + kRetry;
	}

	void handle(const Cmd &cmd)
	{
		switch (cmd.kind) {
		case Cmd::Start: {
			want = cmd.name;
			wanting = true;
			bool byDefault = false;
			obs_source_t *s = attached.load() ? resolve(byDefault) : nullptr;
			if (s && s == attached.load()) {
				// Already listening to it (Studio applies its voice settings again): no gap in the audio.
				attachedByDefault = byDefault;
				say(watch.lost() ? "error" : "on", watch.lost() ? kLost : "");
			} else {
				detachNow();
				tryAttach(true);
			}
			if (s) {
				obs_source_release(s);
			}
			break;
		}
		case Cmd::Stop:
			wanting = false;
			detachNow();
			say("off", "");
			break;
		case Cmd::Detach:
		case Cmd::Quit:
			wanting = false;
			detachNow();
			lastState.clear();
			lastReason.clear();
			break;
		case Cmd::Changed:
			if (wanting && !attached.load()) {
				tryAttach(false);
			}
			break;
		case Cmd::Renamed:
			// The default rule follows the Mic/Aux channel, not a name: a rename changes nothing then.
			if (cmd.source && cmd.source == attached.load() && !attachedByDefault) {
				detachNow();
				say("off", kMissing);
			}
			if (wanting && !attached.load()) {
				tryAttach(false); // another source may now have the wanted name
			}
			break;
		case Cmd::Gone:
			if (cmd.source && cmd.source == attached.load()) {
				detachNow();
				say("off", kMissing);
				if (wanting) {
					tryAttach(false); // the default rule may find another microphone
				}
			}
			break;
		}
	}

	void pump(std::vector<float> &buf)
	{
		if (!attached.load(std::memory_order_relaxed) || !resampler) {
			return;
		}
		const std::size_t ch = (std::size_t)resampler->channels();
		const std::size_t max = buf.size() / ch * ch;
		bool got = false;
		std::size_t n;
		std::int16_t frame[Resampler::kFrameSamples];
		float level = 0.0f;
		while ((n = ring.read(buf.data(), max)) > 0) {
			got = true;
			resampler->pushInterleaved(buf.data(), n / ch);
			while (resampler->pop(frame, level)) {
				try {
					if (callbacks.pcm) {
						callbacks.pcm(level, frame);
					}
				} catch (...) {
				}
			}
		}
		const auto now = Clock::now();
		const MicWatch::Event ev = got ? watch.frames(now) : watch.tick(now);
		if (ev == MicWatch::Event::Lost) {
			say("error", kLost);
		} else if (ev == MicWatch::Event::Back) {
			say("on", "");
		}
		const std::uint64_t dropped = ring.dropped();
		if (dropped != droppedLogged) {
			if (droppedLogged == 0) {
				blog(LOG_WARNING,
				     "[certifried-bridge] voice: some mic audio was dropped (the tap fell behind)");
			}
			droppedLogged = dropped;
		}
	}

	void run()
	{
		std::vector<float> buf(8192);
		for (;;) {
			std::deque<Cmd> cmds;
			{
				std::unique_lock<std::mutex> lock(mutex);
				wake.wait_for(lock, kPoll, [&] { return !queue.empty(); });
				cmds.swap(queue);
			}
			bool quit = false;
			for (const Cmd &cmd : cmds) {
				try {
					handle(cmd);
				} catch (...) {
					blog(LOG_WARNING, "[certifried-bridge] voice: a mic request failed");
				}
				quit = quit || cmd.kind == Cmd::Quit;
				std::lock_guard<std::mutex> lock(mutex);
				doneSeq = cmd.seq;
				doneCv.notify_all();
			}
			if (quit) {
				return;
			}
			try {
				pump(buf);
				if (wanting && !attached.load() && Clock::now() >= nextRetry) {
					tryAttach(false);
				}
			} catch (...) {
				blog(LOG_WARNING, "[certifried-bridge] voice: the mic tap failed a step");
			}
		}
	}

	// OBS's audio callback: copy, nothing else (see the header).
	static void onAudio(void *param, obs_source_t *source, const struct audio_data *data, bool /* muted: ignored */)
	{
		auto *self = static_cast<Impl *>(param);
		if (!data || !data->frames || source != self->attached.load(std::memory_order_acquire)) {
			return;
		}
		const int ch = self->channels.load(std::memory_order_relaxed);
		const float *planes[MAX_AV_PLANES] = {};
		for (int c = 0; c < ch && c < MAX_AV_PLANES; ++c) {
			planes[c] = reinterpret_cast<const float *>(data->data[c]);
		}
		self->ring.write(planes, (std::size_t)ch, data->frames);
	}

	static obs_source_t *sourceOf(calldata_t *cd)
	{
		return static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	}

	static void onCreate(void *param, calldata_t *) { static_cast<Impl *>(param)->post({Cmd::Changed}); }

	static void onRename(void *param, calldata_t *cd)
	{
		Cmd cmd{Cmd::Renamed};
		cmd.source = sourceOf(cd);
		static_cast<Impl *>(param)->post(std::move(cmd));
	}

	static void onGone(void *param, calldata_t *cd)
	{
		Cmd cmd{Cmd::Gone};
		cmd.source = sourceOf(cd);
		static_cast<Impl *>(param)->post(std::move(cmd));
	}

	void connect(bool on)
	{
		signal_handler_t *sh = obs_get_signal_handler();
		if (!sh) {
			return;
		}
		if (on) {
			signal_handler_connect(sh, "source_create", onCreate, this);
			signal_handler_connect(sh, "source_rename", onRename, this);
			signal_handler_connect(sh, "source_remove", onGone, this);
			signal_handler_connect(sh, "source_destroy", onGone, this);
		} else {
			signal_handler_disconnect(sh, "source_create", onCreate, this);
			signal_handler_disconnect(sh, "source_rename", onRename, this);
			signal_handler_disconnect(sh, "source_remove", onGone, this);
			signal_handler_disconnect(sh, "source_destroy", onGone, this);
		}
	}
};

MicTap::MicTap(Callbacks callbacks) : impl_(std::make_unique<Impl>(std::move(callbacks))) {}

MicTap *MicTap::create(Callbacks callbacks)
{
	auto *tap = new MicTap(std::move(callbacks)); // never deleted (see the header)
	tap->impl_->connect(true);
	Impl *impl = tap->impl_.get();
	tap->impl_->worker = std::thread([impl] { impl->run(); });
	return tap;
}

void MicTap::start(const std::string &deviceId)
{
	if (impl_->shutDown) {
		return;
	}
	Impl::Cmd cmd{Impl::Cmd::Start};
	cmd.name = deviceId;
	impl_->post(std::move(cmd));
}

void MicTap::stop()
{
	if (!impl_->shutDown) {
		impl_->post({Impl::Cmd::Stop});
	}
}

void MicTap::detach()
{
	if (!impl_->shutDown) {
		impl_->waitDone(impl_->post({Impl::Cmd::Detach}));
	}
}

void MicTap::shutdown()
{
	if (impl_->shutDown) {
		return;
	}
	impl_->shutDown = true;
	impl_->connect(false); // after this no signal handler of ours runs
	impl_->post({Impl::Cmd::Quit});
	if (impl_->worker.joinable()) {
		impl_->worker.join();
	}
}

json MicTap::sources()
{
	return micSourceList(candidates());
}

bool MicTap::describe(const std::string &deviceId, MicSourceInfo &out)
{
	bool byDefault = false;
	obs_source_t *s = resolveDeviceId(deviceId, byDefault);
	if (!s) {
		return false;
	}
	out = infoOf(s);
	obs_source_release(s);
	return true;
}

void addMicMethods(HostMethods &methods, MicTap &tap)
{
	methods.add("mic.sources", [](const json &, Reply reply) { reply.ok(MicTap::sources()); });
	methods.add("mic.start", [&tap](const json &params, Reply reply) {
		std::string deviceId;
		const std::string why = parseMicStart(params, deviceId);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		tap.start(deviceId);
		reply.ok(json::object());
	});
	methods.add("mic.stop", [&tap](const json &, Reply reply) {
		tap.stop();
		reply.ok(json::object());
	});
}

} // namespace cf
