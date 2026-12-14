#pragma once

// "May the video settings and the outputs be rebuilt now?" (Task 3.3, fix rounds 1 and 2). Header-only, so the
// performance guard (its core unit tests and its not-live fixes) and the frontend's procs (build rule G01, included by
// a relative path through rule G02) apply the very same rule. No Qt.
//
// Busy, when any of these holds:
//   - frontendBusy: the frontend runs an output (streaming, recording, replay buffer, virtual camera), or a stream is
//     being prepared (OBSBasic::setupStreamingGuard not ready: Enhanced Broadcasting builds its encoders on a thread
//     pool worker before STREAMING_STARTING is sent). The guard asks the frontend through the proc
//     certifried_frontend_busy (rule G01) for the second part;
//   - anyOutputActive: some libobs output is active or reconnecting (obs_output_active covers both);
//   - anyOutputStarting: some libobs output signalled "starting" and has not yet signalled "start", "activate" or
//     "stop". libobs signals "starting" synchronously from obs_output_start only when the start call succeeded
//     (libobs/obs-output.c obs_output_start; with a delay, obs-output-delay.c obs_output_delay_start after the data
//     capture began, when the output is already active), then "start"/"activate" once it runs (for an output that
//     starts synchronously, before obs_output_start returns) or "stop" when it gives up. A start that fails at once never enters "starting", so no timer is needed, and an output that waits for ever
//     (an SRT listener with listen_timeout=-1) stays busy until it really starts or stops.
//
// The watcher connects to each output's signal handler. libobs has no "output created" signal, so the owner calls
// refresh() at every frontend event isOutputStartingEvent() names (STREAMING/RECORDING/REPLAY_BUFFER *_STARTING and
// *_STARTED, and VIRTUALCAM_STARTED: the frontend creates its outputs before it sends *_STARTING and starts them right
// after it, on the same thread), once a second (the performance guard), and right before deciding. An output a plugin creates and
// starts within one UI-thread turn, with no refresh in between, is only seen once it is active (documented residual).

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace cf {

// The shared rule.
inline bool outputsBusy(bool frontendBusy, bool anyOutputActive, bool anyOutputStarting)
{
	return frontendBusy || anyOutputActive || anyOutputStarting;
}

// Pure: which outputs (by key) are between "starting" and "start"/"activate"/"stop". Bounded to kMax keys.
class OutputStarts {
public:
	static constexpr size_t kMax = 256;

	void starting(std::uintptr_t key)
	{
		if (key == 0 || isStarting(key) || keys_.size() >= kMax) {
			return;
		}
		keys_.push_back(key);
	}
	// "start", "activate" or "stop": the start is over either way.
	void ended(std::uintptr_t key) { forget(key); }
	// The output is gone.
	void forget(std::uintptr_t key)
	{
		for (size_t i = 0; i < keys_.size(); ++i) {
			if (keys_[i] == key) {
				keys_.erase(keys_.begin() + static_cast<std::ptrdiff_t>(i));
				return;
			}
		}
	}
	bool isStarting(std::uintptr_t key) const
	{
		for (std::uintptr_t k : keys_) {
			if (k == key) {
				return true;
			}
		}
		return false;
	}
	bool any() const { return !keys_.empty(); }
	size_t size() const { return keys_.size(); }

private:
	std::vector<std::uintptr_t> keys_;
};

#ifdef CF_OUTPUT_BUSY_LIBOBS
// Watches every libobs output's start signals (needs <obs.h> included before this header). refresh() and the watched
// list belong to one thread (the Qt UI thread); the signal callbacks come from any thread and only touch the
// mutex-guarded OutputStarts. Never destroyed (a static in a pinned module / in the frontend): libobs may call the
// callbacks until each output is destroyed, and outputs have no "destroy" signal, so a watched output that went away is
// found by its expired weak reference at the next refresh.
class OutputWatch {
public:
	static constexpr size_t kMaxWatched = 256;

	void refresh()
	{
		// Drop outputs that are gone (their weak reference expired). No lock is held while calling libobs.
		for (size_t i = 0; i < watched_.size();) {
			obs_output_t *alive = obs_weak_output_get_output(watched_[i].weak);
			if (alive) {
				obs_output_release(alive);
				++i;
				continue;
			}
			obs_weak_output_release(watched_[i].weak);
			{
				std::lock_guard<std::mutex> lock(mutex_);
				starts_.forget(watched_[i].key);
			}
			watched_.erase(watched_.begin() + static_cast<std::ptrdiff_t>(i));
		}
		// Weak references to every output, taken inside the enumeration, connected outside it.
		std::vector<Watched> seen;
		obs_enum_outputs(
			[](void *param, obs_output_t *output) {
				auto *v = static_cast<std::vector<Watched> *>(param);
				if (v->size() < kMaxWatched) {
					v->push_back({reinterpret_cast<std::uintptr_t>(output),
						      obs_output_get_weak_output(output)});
				}
				return true;
			},
			&seen);
		for (Watched &w : seen) {
			bool known = false;
			for (const Watched &k : watched_) {
				if (k.key == w.key && obs_weak_output_references_output(
							      k.weak, reinterpret_cast<obs_output_t *>(w.key))) {
					known = true;
				}
			}
			obs_output_t *output =
				known || watched_.size() >= kMaxWatched ? nullptr : obs_weak_output_get_output(w.weak);
			if (output) {
				signal_handler_t *sh = obs_output_get_signal_handler(output);
				signal_handler_connect(sh, "starting", &OutputWatch::onStarting, this);
				signal_handler_connect(sh, "start", &OutputWatch::onEnded, this);
				signal_handler_connect(sh, "activate", &OutputWatch::onEnded, this);
				signal_handler_connect(sh, "stop", &OutputWatch::onEnded, this);
				obs_output_release(output);
				watched_.push_back(w);
			} else {
				obs_weak_output_release(w.weak);
			}
		}
	}

	bool anyStarting()
	{
		std::lock_guard<std::mutex> lock(mutex_);
		return starts_.any();
	}

	// Any libobs output active or reconnecting. Any thread.
	static bool anyActive()
	{
		bool active = false;
		obs_enum_outputs(
			[](void *param, obs_output_t *output) {
				if (obs_output_active(output)) {
					*static_cast<bool *>(param) = true;
					return false;
				}
				return true;
			},
			&active);
		return active;
	}

private:
	struct Watched {
		std::uintptr_t key;
		obs_weak_output_t *weak;
	};

	static std::uintptr_t keyOf(calldata_t *cd)
	{
		return reinterpret_cast<std::uintptr_t>(calldata_ptr(cd, "output"));
	}
	static void onStarting(void *data, calldata_t *cd)
	{
		auto *self = static_cast<OutputWatch *>(data);
		std::lock_guard<std::mutex> lock(self->mutex_);
		self->starts_.starting(keyOf(cd));
	}
	static void onEnded(void *data, calldata_t *cd)
	{
		auto *self = static_cast<OutputWatch *>(data);
		std::lock_guard<std::mutex> lock(self->mutex_);
		self->starts_.ended(keyOf(cd));
	}

	std::vector<Watched> watched_; // refresh()'s thread only
	std::mutex mutex_; // guards starts_ (taken inside libobs's signal callbacks; nothing else is held then)
	OutputStarts starts_;
};
#endif

#ifdef CF_OUTPUT_BUSY_FRONTEND
// The frontend events after which outputs may exist that were not there at the last refresh (needs
// obs-frontend-api.h): the frontend creates them before sending *_STARTING and starts them right after it.
inline bool isOutputStartingEvent(enum obs_frontend_event event)
{
	return event == OBS_FRONTEND_EVENT_STREAMING_STARTING || event == OBS_FRONTEND_EVENT_RECORDING_STARTING ||
	       event == OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTING || event == OBS_FRONTEND_EVENT_STREAMING_STARTED ||
	       event == OBS_FRONTEND_EVENT_RECORDING_STARTED || event == OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED ||
	       event == OBS_FRONTEND_EVENT_VIRTUALCAM_STARTED;
}
#endif

} // namespace cf
