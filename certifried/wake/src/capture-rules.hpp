#pragma once

// certifried-wake.exe's mic rules, split out of capture.cpp so they are unit tested (tests/capture-rules-test.cpp):
// which capture device to open after a failure, and how long to wait first. No Win32, no clock: times are passed in,
// in milliseconds.
//
// "Chosen" is the endpoint wake.json names (the mic Studio's voice uses); "Default" is the Windows default recording
// device. When the chosen endpoint fails (unplugged, Voicemeeter restarting), it is tried again after 1 s and 2 s,
// then the default device is used, then retries back off up to 30 s. Never faster than 1 s. Only a capture that
// delivered audio for kHealthyCaptureMs starts the sequence over.
//
// While the default stands in because the chosen endpoint was missing (not there, or not active), the capture looks
// for it every kChosenProbeMs and goes back to it when it reappears. Going back keeps the backoff: a chosen endpoint
// that is there but will not open (Windows' microphone privacy setting, another program holding it exclusively) does
// not reset it, and is not looked for again until it has been missing.

#include <cstdint>
#include <string>

namespace cfwake {

enum class CaptureDevice { Chosen, Default };

// Which of Windows' default recording devices "Default" is (IMMDeviceEnumerator::GetDefaultAudioEndpoint's role).
enum class DefaultRole {
	Console,        // eConsole: "the default recording device"
	Communications, // eCommunications: "the default communications device", the one OBS opens for a mic source set
			// to "Default" (win-wasapi.cpp InitDevice), so the mic Studio's voice hears
};

// What wake.json's endpointId asks for (final review, Important 1).
struct EndpointChoice {
	bool named = false; // a Windows endpoint id: open that one; the default stands in when it fails
	DefaultRole role = DefaultRole::Console; // the default to open (named: the one that stands in), and to follow
};

// "communications": Windows' default communications device (what the app writes for a mic source on OBS's "Default"),
// followed when that default changes. "default" or "": Windows' default recording device (console), followed likewise
// (wake.json files written before "communications" existed keep their meaning). Anything else is an endpoint id, with
// the console default standing in when it fails.
EndpointChoice endpointChoice(const std::string &endpointId);

// Why a capture ended.
enum class CaptureFault {
	Missing, // the device is not there: no such endpoint, unplugged, disabled
	Failed,  // it is there, but would not open, stopped, or delivered no audio
};

// The capture that just ended (times on one monotonic clock). An open that failed: both equal (no audio).
struct CaptureRun {
	std::int64_t openedMs = 0;    // when it started capturing
	std::int64_t lastAudioMs = 0; // when it last delivered audio; openedMs when it delivered none
};

struct CaptureRetry {
	CaptureDevice device = CaptureDevice::Default;
	std::int64_t delayMs = 0;
};

inline constexpr std::int64_t kRetryMinMs = 1000;
inline constexpr std::int64_t kRetryMaxMs = 30000;
// A capture that delivered audio at least this long was healthy: when it stops, the retries start again from the
// first. Time with no audio (a silent, stuck endpoint) does not count.
inline constexpr std::int64_t kHealthyCaptureMs = 10000;
// While the default device stands in for a missing chosen endpoint, how often to look whether it is back.
inline constexpr std::int64_t kChosenProbeMs = 30000;

class CaptureRules {
public:
	// chosenIsDefault: wake.json names no endpoint ("default"), so there is nothing to fall back from.
	explicit CaptureRules(bool chosenIsDefault);

	// The device to open first, and the one in use now.
	CaptureDevice current() const;

	// `current()` could not be opened, or it stopped. Returns the device to open next and how long to wait before
	// opening it (at least kRetryMinMs).
	CaptureRetry onFailure(CaptureFault fault, const CaptureRun &run);

	// The default device stands in for the chosen endpoint.
	bool fallenBack() const;

	// The default stands in because the chosen endpoint was missing: look for it (every kChosenProbeMs, and before
	// each retry) and call onChosenBack() when it is there.
	bool probeChosen() const;

	// The missing chosen endpoint is there again: open it next. The backoff is kept (only a healthy capture resets
	// it), and it is not looked for again unless it goes missing again.
	void onChosenBack();

	// How long a capture delivered audio (0 for an open that failed or a capture that never delivered any).
	static std::int64_t audioMs(const CaptureRun &run);

private:
	bool chosenIsDefault_;
	int failures_ = 0;           // since the last healthy capture
	bool chosenMissing_ = false; // the chosen endpoint's last failure was Missing
	CaptureDevice current_;
};

} // namespace cfwake
