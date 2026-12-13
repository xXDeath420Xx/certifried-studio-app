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
//
// Nothing here takes input from the request.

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
};

// True when CF_SMOKE is "1".
bool smokeMode();

// obs_module_post_load. The state lives until the process ends (obs-websocket may call until it unloads).
void registerGuardSmokeVendor(std::shared_ptr<GuardSmokeState> state);

} // namespace cf::guard
