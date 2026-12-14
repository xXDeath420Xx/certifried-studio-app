#pragma once

// One "Veyra (enhanced capture)" source's worker thread (Task 5.4): everything the source says to the bridge and to
// headless Veyra's control API (veyra-fork docs/HEADLESS.md) happens here, never on OBS's render, tick or UI threads.
//
//   - About once a second while the source wants Veyra (shown, "Keep Veyra running when hidden", or in its stop delay
//     after it was hidden): certifried_veyra_ensure (the bridge starts veyra-headless.exe if it does not run; the
//     answer names the control port, session and token once it is ready). Otherwise certifried_veyra_info every 5 s.
//   - Shown (or kept running): POST /start {device, preset} once per session and again when those settings change; a
//     preset-only change is POST /preset. A capture that went idle or failed (not "no Veyra install") is started again
//     at most every 15 s. Hidden: after the stop delay (10 s by default) POST /stop, once.
//   - GET /status every second and /devices, /presets every 5 s while connected (for the properties); the on-screen
//     state comes from the shared header, not from here.
//   - Every request has a 1 s deadline: a timeout means "busy" and is tried again on the next round.
//   - With the adapter OBS renders on known (setAdapter, from the render thread), the D3D12 device that opens the
//     shared fence by name is made here once (frame-reader.hpp makeFenceOpener).
//   - The status frame's text is applied to the source's text child here too (applyText), so text rendering never
//     runs on the render thread.
// The token stays in this object's memory only; nothing here logs it. CF_SMOKE=1 with CF_SMOKE_VEYRA_SESSION=<16 hex>
// skips the bridge and the API and reads that session (the smoke test's producer).

#include "core/control-rules.hpp"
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

struct SourceSettings {
	std::string device;  // a /devices id, or "" for the device Veyra used last
	std::string preset;  // a /presets name, or "" for Veyra's current effects
	std::string folder;  // the "Veyra folder" setting (UTF-8), "" to find it
	bool keepRunning = false;
	int stopDelaySeconds = 10;
};

// What the properties show (a copy; no secrets).
struct ControlView {
	ChildState child = ChildState::Unknown;
	std::string childText;
	InstallInfo install;
	bool connected = false;
	std::optional<VeyraStatus> status;
	DeviceList devices;
	std::vector<std::string> presets;
	std::string refused; // why the last /start or /preset was refused, plain words
	GuardView guard;
};

class VeyraControl {
public:
	// applyText(text, height): runs on the worker when the wanted status text or the source height changed.
	explicit VeyraControl(std::function<void(const std::string &text, uint32_t height)> applyText);
	~VeyraControl(); // stop()
	VeyraControl(const VeyraControl &) = delete;
	VeyraControl &operator=(const VeyraControl &) = delete;

	void setSettings(const SourceSettings &s);
	void setShowing(bool showing);
	void setAdapter(const Luid &luid);
	void setStatusText(const std::string &text, uint32_t height);
	// Ends the worker: it is checked before every request, so this waits for one request's deadline (1 s) at most.
	void stop();

	// Cheap, for the render thread.
	std::string session() const;
	std::shared_ptr<FenceOpener> opener() const;
	ChildState child() const;
	std::string childText() const;

	ControlView view() const;
	// The bridge's install answer now (UI thread, for the properties): at most a few ms (cached lookups).
	BridgeAnswer infoNow(const std::string &folder) const;
	static GuardView guardNow();

private:
	struct Connection {
		int port = 0;
		std::string session, token;
	};
	void run();
	void round();
	void dropConnection();
	bool stopping() const;
	int64_t nowMs() const;

	std::function<void(const std::string &, uint32_t)> applyText_;
	const std::chrono::steady_clock::time_point epoch_ = std::chrono::steady_clock::now();

	mutable std::mutex mutex_; // everything below
	std::condition_variable wake_;
	bool stopping_ = false;
	SourceSettings settings_;
	uint64_t settingsVersion_ = 0;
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

	// Worker only.
	std::optional<Connection> conn_;
	uint64_t startedVersion_ = 0;   // settingsVersion_ of the last /start sent in this session
	bool started_ = false;          // a /start was accepted (or refused) in this session
	bool stopped_ = false;          // the /stop after hiding was sent
	std::string sentDevice_, sentPreset_;
	int64_t lastStart_ = -1000000, lastInfo_ = -1000000, lastLists_ = -1000000, lastGuard_ = -1000000;

	std::mutex stopMutex_;
	std::thread thread_;
};

} // namespace cf::veyra
