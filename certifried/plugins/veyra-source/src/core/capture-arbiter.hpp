#pragma once

// One capture, many sources (Task 5.4 fix round 1, review I1). Every "Veyra (enhanced capture)" source talks to the same
// veyra-headless process, so the capture is shared: one source must never stop or restart it while another still
// shows it. All sources of the module share one CaptureArbiter; each source's worker asks it what to send.
//
//   - A source HOLDS the capture while it is shown, while "Keep Veyra running when hidden" is on, or during its stop
//     delay after it was hidden.
//   - The OWNER is the source that has held it the longest (holdSince; ties by registration order). Only the owner
//     sends /start and /preset, with its own device and preset. Rule for different settings: the first source to hold
//     owns the capture; the others show that same capture (their properties say so) and ownership moves only when the
//     owner stops holding (hidden past its delay and not kept running). Then the next holder's settings apply with one
//     /start if they differ. A source shown again within its delay keeps holding and keeps ownership, so switching
//     scenes back and forth never restarts the capture.
//   - Exactly one /stop is sent, by whichever worker asks first, once no source holds and the capture was started.
//   - One request in flight at a time (another worker is answered Nothing meanwhile; a claim older than 5 s lapses).
//   - The state belongs to one veyra-headless session; a new session starts afresh.
// No libobs, no threads of its own: tests/capture-arbiter-test.cpp. Thread-safe (one mutex); times are milliseconds on
// one steady clock shared by all callers.

#include "control-rules.hpp"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace cf::veyra {

struct SourceWant {
	bool showing = false;
	bool keepRunning = false;
	int64_t hiddenAt = -1;   // when it was last hidden; -1 never
	int64_t stopDelayMs = 10000;
	std::string device, preset;
};

struct CapturePlan {
	enum class Kind { Nothing, Start, Preset, Stop };
	Kind kind = Kind::Nothing;
	std::string device, preset; // Start: both; Preset: preset
};

class CaptureArbiter {
public:
	static constexpr int64_t kRestartEveryMs = 15000; // an idle or failed capture is started again at most this often
	static constexpr int64_t kClaimLapseMs = 5000;

	int add();
	void remove(int id);
	void update(int id, const SourceWant &want);

	// Whether the source holds the capture now (its worker keeps Veyra wanted at the bridge while it does).
	bool holds(int id, int64_t nowMs);
	bool owner(int id, int64_t nowMs);
	// Non-empty for a holder that is not the owner and wants other settings: what its properties say.
	std::string sharedNote(int id, int64_t nowMs);
	// The owner's last refused /start or /preset (plain words), "" when none.
	std::string refused() const;

	// What this source's worker should send now. `session`: the connected veyra-headless session; `status`: its last
	// /status (nullopt if none this round).
	CapturePlan next(int id, const std::string &session, const std::optional<VeyraStatus> &status, int64_t nowMs);
	// The answer to a plan next() gave this source. `answered`: an HTTP answer came; `outcome` for Start/Preset.
	void done(int id, const CapturePlan &plan, bool answered, int httpStatus, const StartAnswer &outcome, int64_t nowMs);

private:
	struct Source {
		int id = 0;
		SourceWant want;
		int64_t holdSince = -1; // -1: not holding
	};
	static bool holdsNow(const Source &s, int64_t nowMs);
	void refresh(int64_t nowMs);
	const Source *ownerLocked() const;

	mutable std::mutex mutex_;
	std::vector<Source> sources_;
	int nextId_ = 1;
	std::string session_;
	bool started_ = false, stopped_ = false;
	std::string sentDevice_, sentPreset_;
	int64_t lastStart_ = INT64_MIN / 2;
	int claimBy_ = 0;
	int64_t claimAt_ = 0;
	std::string refused_;
};

} // namespace cf::veyra
