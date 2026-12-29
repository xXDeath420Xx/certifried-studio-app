#pragma once

// One "Veyra (enhanced capture)" source's worker thread (Task 5.4): everything the source says to the bridge and to
// headless Veyra's control API (veyra-fork docs/HEADLESS.md) happens here, never on OBS's render, tick or UI threads.
//
//   - About once a second while the source wants Veyra (shown, "Keep Veyra running when hidden", or in its stop delay
//     after it was hidden): certifried_veyra_ensure (the bridge starts veyra-headless.exe if it does not run; the
//     answer names the control port, session and token once it is ready). Otherwise certifried_veyra_info every 5 s.
//   - What the app's picture is used for (certifried_app_use) decides whether a shown source may let Veyra rest
//     (core/rest-gate.hpp). wake() is called the moment that changes, and from the first need until the picture is there
//     the worker looks every 150 ms, so Veyra is back as soon as it can be.
//   - The capture is shared by every source (one veyra-headless): what to send comes from the module's CaptureArbiter
//     (core/capture-arbiter.hpp). Only the owner (the source that has held the capture longest) sends /start (once per
//     session and when its device changes, or a capture gone idle or failed again at most every 15 s) and /preset (a
//     preset-only change); exactly one /stop goes out once no source is shown, kept running or in its stop delay.
//   - GET /status every second and /devices, /presets every 5 s while connected (for the properties); the on-screen
//     state comes from the shared header, not from here.
//   - Every request has a 1 s deadline: a timeout means "busy" and is tried again on the next round.
//   - With the adapter OBS renders on known (setAdapter, from the render thread), the D3D12 device that opens the
//     shared fence by name is made here once (frame-reader.hpp makeFenceOpener).
//   - The status frame's text is applied to the source's text child here too (applyText), so text rendering never
//     runs on the render thread.
// The token stays in this object's memory only; nothing here logs it. CF_SMOKE=1 with CF_SMOKE_VEYRA_SESSION=<16 hex>
// skips the bridge and the API and reads that session (the smoke test's producer).

#include "core/capture-arbiter.hpp"
#include "core/control-rules.hpp"
#include "core/rest-gate.hpp"
#include "frame-reader.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace cf::veyra {

// What the properties show (a copy; no secrets).
struct ControlView {
	ChildState child = ChildState::Unknown;
	std::string childText;
	InstallInfo install;
	bool connected = false;
	std::optional<VeyraStatus> status;
	DeviceList devices;
	std::vector<std::string> presets;
	std::string refused; // why the owner's last /start or /preset was refused, plain words
	std::string shared;  // non-empty: another source owns the capture with other settings (capture-arbiter.hpp)
	GuardView guard;
};

class VeyraControl {
public:
	// applyText(text, height): runs on the worker when the wanted status text or the source height changed.
	VeyraControl(std::shared_ptr<CaptureArbiter> arbiter, std::function<void(const std::string &text, uint32_t height)> applyText);
	~VeyraControl(); // stop()
	VeyraControl(const VeyraControl &) = delete;
	VeyraControl &operator=(const VeyraControl &) = delete;

	void setSettings(const SourceSettings &s);
	void setShowing(bool showing);
	void setAdapter(const Luid &luid);
	void setStatusText(const std::string &text, uint32_t height);
	void wake(); // something it depends on changed: the next round starts now
	// Ends the worker: it is checked before every request, so this waits for one request's deadline (1 s) at most.
	void stop();

	// Cheap, for the render thread.
	std::string session() const;
	std::shared_ptr<FenceOpener> opener() const;
	ChildState child() const;
	std::string childText() const;
	bool resting() const { return resting_.load(); }

	ControlView view() const;
	// The bridge's install answer now (UI thread, for the properties): at most a few ms (cached lookups).
	BridgeAnswer infoNow() const;
	static GuardView guardNow();

private:
	struct Connection {
		int port = 0;
		std::string session, token;
	};
	void run();
	void round();
	void needed(bool wanted, int64_t t);
	void dropConnection();
	bool stopping() const;
	int64_t nowMs() const;

	std::shared_ptr<CaptureArbiter> arbiter_;
	const int id_;
	std::function<void(const std::string &, uint32_t)> applyText_;

	mutable std::mutex mutex_; // everything below
	std::condition_variable wake_;
	bool stopping_ = false;
	bool poked_ = false; // something changed since the last round began
	SourceSettings settings_;
	bool showing_ = false;
	int64_t hiddenAt_ = -1; // when it was last hidden; -1 never shown
	std::optional<Luid> adapter_;
	std::shared_ptr<FenceOpener> opener_;
	bool openerTried_ = false;
	std::string wantedText_;
	uint32_t wantedHeight_ = 0;
	std::string appliedText_;
	uint32_t appliedHeight_ = 0;
	ControlView view_;
	std::string smokeSession_;
	std::string currentSession_; // conn_'s session, for the render thread

	std::atomic<bool> resting_{false};

	// Worker only.
	RestGate rest_;
	bool held_ = false;       // the last round held the capture
	bool there_ = false;      // since it holds it: the picture is there
	bool cold_ = false;       // since it holds it: Veyra did not run yet
	int64_t neededAt_ = 0;    // when it began to hold it
	std::optional<Connection> conn_;
	int64_t lastInfo_ = INT64_MIN / 2, lastLists_ = INT64_MIN / 2, lastGuard_ = INT64_MIN / 2;

	std::mutex stopMutex_;
	std::thread thread_;
};

} // namespace cf::veyra
