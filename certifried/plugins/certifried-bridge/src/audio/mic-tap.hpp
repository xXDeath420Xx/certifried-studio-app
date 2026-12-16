#pragma once

// Voice commands' microphone (Task 2.9): an OBS audio source, tapped, as 16 kHz mono PCM16 for studio-engine. It
// replaces Electron Studio's hidden audio window (desktop/studio/src/renderer/audio.js getUserMedia + voice-worklet.js).
//
// Host methods (addMicMethods; studio-engine's shim maps voice:start/voice:stop/audio:devices 'audioinput' to them):
//   mic.sources            -> [{id: source name, label: source name}]: the audio sources of the global audio channels
//                             1-6 and of the scenes, microphones first (mic-rules.hpp micSourceList)
//   mic.start {deviceId}   -> {} at once (accept, not completion); then mic.state events. deviceId is a source name;
//                             "", "default" and "communications" mean the global Mic/Aux source, else the first
//                             wasapi_input_capture (mic-rules.hpp pickDefaultMic)
//   mic.stop               -> {}; then mic.state {state:'off'}
// Events (bridge -> engine; the shim turns them into voice:mic / voice:pcm + voice:level):
//   mic.state {state:'on'}                              listening (also again when audio returns after DeviceLost)
//   mic.state {state:'off', reason:'source_missing'}    the source was removed, renamed or destroyed, or no source has
//                                                       that name; the tap attaches again by itself when a source with
//                                                       that name appears (source_create / source_rename, and a check
//                                                       every 2 s)
//   mic.state {state:'error', reason:'DeviceLost'}      no audio at all for 3 s (audio.js's watchdog), said once
//   mic.state {state:'off'}                             after mic.stop
//   type 0x02 frames                                    512 samples + level each (engine/frame.hpp)
//
// libobs 33.0.3 has one audio capture callback, obs_source_audio_capture_t(param, source, audio_data, bool muted)
// (libobs/obs.h). OBS calls it from source_output_audio_data with the source's audio after its filters and before its
// volume and mute (libobs/obs-source.c), under the source's audio_cb_mutex, on the thread that output the audio. The
// tap ignores `muted`: the mic is heard even when it is muted in the mix (the "muted variant" of the plan). The
// callback only copies into a lock-free ring (mic-rules.hpp SampleRing): no lock, no allocation, no Qt, never waits.
// One worker thread resamples (resampler.hpp) and writes the frames.
//
// Sources go away while tapped: the tap holds only a weak reference. It listens to the global source_remove,
// source_destroy, source_rename and source_create signals, and removes its callback through a strong reference taken
// from the weak one. A source destroyed before that (its callback list is freed with it) can still be inside the
// callback for a moment, so the callback's context (this object) is never freed, and the callback ignores any source
// but the one attached now.

#include "engine/host-methods.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace cf {

// The OBS source a mic.start request resolved to (wake-to-open: the bridge writes its Windows endpoint to wake.json,
// wake/wake-config.hpp).
struct MicSourceInfo {
	std::string name;
	std::string kind;                                   // obs_source_get_unversioned_id
	nlohmann::json settings = nlohmann::json::object(); // the source's own settings (obs_data_get_json)
};

class MicTap {
public:
	struct Callbacks {
		// mic.state; reason "" means none. Called on the tap's worker thread.
		std::function<void(const std::string &state, const std::string &reason)> state;
		// One frame of exactly 512 samples and its level. Called on the tap's worker thread.
		std::function<void(float level, const std::int16_t *samples)> pcm;
		// The tap attached to the source with this name (after mic.start, or when the source it waited for
		// appeared). Called on the tap's worker thread, before mic.state on. Optional. Only the name: the source's
		// settings are read on the Qt thread (describe), never on the worker.
		std::function<void(const std::string &sourceName)> attached;
	};

	// Starts the worker and connects the global source signals. The object is never deleted (see above).
	static MicTap *create(Callbacks callbacks);

	// mic.start: listens to that source (or waits for it). Returns at once.
	void start(const std::string &deviceId);
	// mic.stop: stops listening, then mic.state off. Returns at once.
	void stop();
	// studio-engine went away (it restarts, or the app quits): stops listening without any event. Returns when done.
	void detach();
	// The app quits: detach, disconnect the signals and end the worker. Returns when done; later calls do nothing.
	void shutdown();

	// mic.sources's answer. Any thread.
	static nlohmann::json sources();

	// The source mic.start {deviceId} would listen to now (its name first; "", "default" and "communications" then
	// mean the Mic/Aux source, else the first wasapi_input_capture). False when there is none. Qt thread only, while
	// OBS's sources exist (not after OBS_FRONTEND_EVENT_EXIT: ClearSceneData has released them): obs_data_get_json
	// replaces the settings object's cached text, which the frontend's properties dialog reads on the Qt thread too.
	static bool describe(const std::string &deviceId, MicSourceInfo &out);

	struct Impl;

private:
	explicit MicTap(Callbacks callbacks);
	MicTap(const MicTap &) = delete;
	MicTap &operator=(const MicTap &) = delete;
	~MicTap() = delete;

	std::unique_ptr<Impl> impl_;
};

// mic.sources, mic.start and mic.stop (Qt thread).
void addMicMethods(HostMethods &methods, MicTap &tap);

} // namespace cf
