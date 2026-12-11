#pragma once

// The smoke test's obs-websocket vendor "certifried-smoke" (Task 2.7). It exists only when the app was started with
// CF_SMOKE=1 (certifried/tests/smoke/smoke.mjs); a normal start registers nothing. Requests (CallVendorRequest):
//
//   dock          -> {studioDock, visible, loaded, pageTitle, status, probeRuns}   the Studio dock right now
//   probe         -> {started}   runs window.studio.call('state:get') in the Studio dock (only once its page loaded)
//   probe-result  -> {done, result}   result: {ok, state} or {ok:false, error}, once the page has answered
//
// The probe answers through the page title (dock-rules.hpp smokeProbeScript): obs-browser panels have no other way
// back from a page. Nothing here takes a script or an address from the request.

#include "docks/studio-docks.hpp"

#include <functional>
#include <memory>

namespace cf {

// True when CF_SMOKE is "1".
bool smokeMode();

// obs_module_post_load. `runProbe` is called on obs-websocket's thread: it must hand the work to the Qt thread.
void registerSmokeVendor(std::shared_ptr<DockSmokeState> state, std::function<void()> runProbe);

} // namespace cf
