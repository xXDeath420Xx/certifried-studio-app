#pragma once

// The smoke test's obs-websocket vendor for the guard, "certifried-guard-smoke" (Task 3.3). Like the bridge's
// "certifried-smoke" (certifried-bridge/src/smoke/smoke-vendor.hpp) it exists only when the app was started with
// CF_SMOKE=1 (certifried/tests/smoke/smoke.mjs); a normal start registers nothing. Requests (CallVendorRequest):
//
//   state   -> {dock, samples, streaming, recording, busy,
//               fixes:[{id, liveSafe, canApply, button}]}
//              dock: the Performance dock was added; samples: monitor samples the dock has shown; canApply: the same
//              canApply(fix, outputsBusyNow()) the dock's buttons use, evaluated now; button: the dock's last state
//              for that fix (hidden, apply, waiting, unavailable, undo)
//   latest  -> {found, json}   the text performance_guard_latest returns, called through obs_get_proc_handler()
//              (ruling R6), exactly as another plugin would call it
//   frontend-probe {reset} -> {started}   on the Qt UI thread: the frontend procs of rule G01,
//              certifried_frontend_busy and, only when reset is true, certifried_reset_outputs (the smoke asks for it
//              only while it records, when the rule must refuse); frontend-probe-result -> {done, found, frontendBusy,
//              busyRule, resetAsked, resetFound, resetDone}   (busyRule: the guard's outputsBusyForReset() then)
//   elevation -> {elevated, gpuPriority, renderLagSeen, offer, thirdPartyPlugins, crashFlagged}   (Task 3.4) whether
//              this copy runs elevated, what this run's OBS log says about the GPU priority (success, failed,
//              absent), whether render_lag was seen, whether the dock offers "Restart elevated", the plugins view's
//              counts, and the third-party module files as thirdParty:[{file}] (at most 64)
//
// Nothing here takes input from the request but the reset flag.

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace cf::guard {

struct GuardSmokeState {
	std::mutex mutex;
	bool dock = false;
	uint64_t samples = 0;
	std::vector<std::pair<std::string, std::string>> buttons; // fix id, button state
	struct Elevation {
		bool elevated = false, renderLagSeen = false, offer = false;
		std::string gpuPriority = "absent";
		uint64_t thirdPartyPlugins = 0, crashFlagged = 0;
		std::vector<std::string> thirdPartyFiles; // at most 64
	} elevation;
	struct Probe {
		bool done = false, found = false, frontendBusy = false, busyRule = false;
		bool resetAsked = false, resetFound = false, resetDone = false;
	} probe;
};

// True when CF_SMOKE is "1".
bool smokeMode();

// obs_module_post_load. The state lives until the process ends (obs-websocket may call until it unloads).
void registerGuardSmokeVendor(std::shared_ptr<GuardSmokeState> state);

} // namespace cf::guard
