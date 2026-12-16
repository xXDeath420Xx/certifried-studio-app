#pragma once

// certifried-wake.exe's mic rules, split out of capture.cpp so they are unit tested (tests/capture-rules-test.cpp):
// which capture device to open after a failure, and how long to wait first. No Win32, no clock: times are passed in,
// in milliseconds.
//
// "Chosen" is the endpoint wake.json names (the mic Studio's voice uses); "Default" is the Windows default recording
// device. When the chosen endpoint fails (unplugged, Voicemeeter restarting), it is tried again after 1 s and 2 s,
// then the default device is used, then retries back off up to 30 s. Never faster than 1 s. While the default stands
// in for the chosen endpoint, the capture looks for the chosen one every kChosenProbeMs and goes back to it.

#include <cstdint>

namespace cfwake {

enum class CaptureDevice { Chosen, Default };

struct CaptureRetry {
	CaptureDevice device = CaptureDevice::Default;
	std::int64_t delayMs = 0;
};

inline constexpr std::int64_t kRetryMinMs = 1000;
inline constexpr std::int64_t kRetryMaxMs = 30000;
// A capture that ran at least this long was healthy: when it stops, the retries start again from the first.
inline constexpr std::int64_t kHealthyCaptureMs = 10000;
// While the default device stands in for the chosen endpoint, how often to look whether the chosen one is back.
inline constexpr std::int64_t kChosenProbeMs = 30000;

class CaptureRules {
public:
	// chosenIsDefault: wake.json names no endpoint ("default"), so there is nothing to fall back from.
	explicit CaptureRules(bool chosenIsDefault);

	// The device to open first, and the one in use now.
	CaptureDevice current() const;

	// Opening `current()` failed, or it stopped delivering audio. ranMs: how long it had captured (0 when the open
	// itself failed). Returns the device to open next and how long to wait before opening it (at least kRetryMinMs).
	CaptureRetry onFailure(std::int64_t ranMs);

	// The default device stands in for the chosen endpoint (look for the chosen one every kChosenProbeMs).
	bool fallenBack() const;

	// The chosen endpoint is present again: open it next, with the retries started again.
	void onChosenBack();

private:
	bool chosenIsDefault_;
	int failures_ = 0; // since the last healthy capture
	CaptureDevice current_;
};

} // namespace cfwake
