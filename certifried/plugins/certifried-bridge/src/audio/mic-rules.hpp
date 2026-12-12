#pragma once

// The pure rules of the voice-command mic tap (Task 2.9, audio/mic-tap.hpp): mic.start's params, which OBS sources
// mic.sources lists and which one an empty name means, the 3 s "no frames" watchdog of Electron Studio's audio
// window (desktop/studio/src/renderer/audio.js SILENT_MS), and the ring that carries the audio from OBS's audio
// callback to the tap's worker without ever blocking.
//
// No libobs, no Windows: unit tested in tests/mic-rules-test.cpp.

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cf {

// mic.start {deviceId}: a string of at most 200 UTF-8 bytes (main.js's own limit for the saved device id); absent or
// null is "". Returns "" when good, else why not.
std::string parseMicStart(const nlohmann::json &params, std::string &deviceId);

// The names that mean "no particular source": "" (the import's voice.obsSource), and Studio's own "default" and
// "communications" (main.js resolveVoiceInput sends "communications" when it found no device to pick). A source
// that really has one of these names is still used by its name first.
bool isDefaultMicName(const std::string &deviceId);

// One OBS source seen by mic.sources: from a global audio channel (1-6) or from a scene.
struct MicCandidate {
	std::string name;
	std::string kind;   // obs_source_get_unversioned_id, e.g. "wasapi_input_capture"
	bool audio = false; // OBS_SOURCE_AUDIO in its output flags
	bool composite =
		false;   // OBS_SOURCE_COMPOSITE (scenes, groups): OBS never calls an audio capture callback for those
	int channel = 0; // the global audio channel 1-6, or 0 for a scene's source
};

inline constexpr int kMicAuxChannel = 3; // the frontend's SOURCE_CHANNEL_MIC_AUDIO ("Mic/Aux")

// True for a source the tap can listen to: an audio source that is not composite, with a name.
bool tappable(const MicCandidate &c);

// mic.sources' answer: [{id: name, label: name, group}] for every tappable candidate, each name once. Microphones
// come first (group "mic": the Mic/Aux channel, then other wasapi_input_capture sources), then other sources ("other"),
// then desktop and application audio ("desktop": channels 1-2, wasapi_output_capture, wasapi_process_output_capture);
// the given order within each group. Without a saved choice Studio picks only among "mic" entries that do not look
// like a mixer bus (main.js resolveVoiceInput, voice-input.js), so it never picks desktop audio or a media source.
nlohmann::json micSourceList(const std::vector<MicCandidate> &candidates);

// What an empty name means: the global Mic/Aux source (channel 3) if it is tappable, else the first tappable
// wasapi_input_capture. "" when there is neither.
std::string pickDefaultMic(const std::vector<MicCandidate> &candidates);

// The "no frames" watchdog (audio.js: armed by the first frame, so a slow start is never taken for a lost device;
// no frames at all for 3 s means the device is gone; said once).
class MicWatch {
public:
	using Clock = std::chrono::steady_clock;
	static constexpr std::chrono::milliseconds kSilent{3000};

	enum class Event { None, Lost, Back };

	// A new source: not armed, not lost.
	void reset();
	// Audio arrived. Back when the source had been reported lost.
	Event frames(Clock::time_point now);
	// Time passed without audio. Lost once, when armed and nothing came for more than kSilent.
	Event tick(Clock::time_point now);

	bool lost() const { return lost_; }

private:
	bool armed_ = false;
	bool lost_ = false;
	Clock::time_point last_{};
};

// Interleaved float audio from OBS's audio callback (one producer) to the tap's worker (one consumer). Lock-free:
// write() never waits and never allocates. A write that does not fit, or that overlaps another write (a callback of
// a source that is going away racing the next source's), is dropped whole and counted.
class SampleRing {
public:
	explicit SampleRing(std::size_t capacityPow2 = std::size_t(1) << 18); // samples; rounded up to a power of 2

	// Producer: `frames` frames of `channels` planes, stored interleaved. False when dropped.
	bool write(const float *const *planes, std::size_t channels, std::size_t frames);

	// Consumer: up to maxSamples samples (whole frames are the caller's business: it reads multiples of channels).
	std::size_t read(float *out, std::size_t maxSamples);
	std::size_t available() const;
	// Consumer: forgets everything written so far.
	void discard();

	std::uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }
	std::size_t capacity() const { return mask_ + 1; }

private:
	std::unique_ptr<float[]> buf_;
	std::size_t mask_;
	std::atomic<std::uint64_t> head_{0}; // written (producer)
	std::atomic<std::uint64_t> tail_{0}; // read (consumer)
	std::atomic<bool> writing_{false};
	std::atomic<std::uint64_t> dropped_{0};
};

} // namespace cf
