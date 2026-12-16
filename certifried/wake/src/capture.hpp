#pragma once

// certifried-wake.exe's mic: WASAPI shared-mode capture on its own thread, so Discord, games and the Studio keep the
// mic too. Windows converts to what the spotter wants (16 kHz mono 32-bit float, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
// AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY). The endpoint is wake.json's (the mic Studio's voice uses: a named endpoint,
// or Windows' default communications device for a mic on OBS's "Default"), otherwise the Windows default recording
// device; when it fails, capture-rules.hpp says what to open next and when.
//
// The thread loads the spotter when it starts and drops it when it stops, so nothing is held while the Studio runs
// (the mic is closed then, not just ignored). Audio never leaves the thread: only "heard it" and the mic's name do.

#include "spotter.hpp"

#include <windows.h>

#include <functional>
#include <string>
#include <thread>

namespace cfwake {

struct CaptureEvents {
	// All called on the capture thread; they must not block (post to the window).
	std::function<void()> onHit;                          // a keyword was heard
	std::function<void(const std::wstring &name)> onMic;  // the mic now in use; "" = none (retrying)
	std::function<void(const std::string &why)> onBroken; // the spotter could not start; the thread has ended
};

class Capture {
public:
	Capture() = default;
	~Capture();
	Capture(const Capture &) = delete;
	Capture &operator=(const Capture &) = delete;

	// Starts the thread. endpointId: a Windows capture endpoint id, "communications" (Windows' default communications
	// device, as OBS opens for a mic set to "Default") or "default" (Windows' default recording device); see
	// capture-rules.hpp endpointChoice.
	void start(const std::string &endpointId, const SpotterConfig &spotter, CaptureEvents events);
	// Stops the thread and waits for it: the mic is closed when this returns.
	void stop();
	bool running() const { return thread_.joinable(); }

private:
	void run(std::string endpointId, SpotterConfig spotterConfig, CaptureEvents events);

	std::thread thread_;
	HANDLE stopEvent_ = nullptr;
};

} // namespace cfwake
