#pragma once

// The smoke test's obs-websocket vendor "certifried-smoke" (Task 2.7). It exists only when the app was started with
// CF_SMOKE=1 (certifried/tests/smoke/smoke.mjs); a normal start registers nothing. Requests (CallVendorRequest):
//
//   dock          -> {studioDock, visible, loaded, pageTitle, status, probeRuns, urlEvents, titleEvents, browser,
//                     serverDocks:[{name, loaded, denied}], trayLabels:[{label}], trayPlace}
//                     (obs_data keeps arrays of objects only)
//   probe         -> {started}   runs window.studio.call('state:get') in the Studio dock (only once its page loaded)
//   probe-result  -> {done, result}   result: {ok, state} or {ok:false, error}, once the page has answered
//   docks-set     {clear?}  -> {started}   a fake docks.set through the bridge's own docks.set handler: the fixed
//                 list testDocksSetParams() (activity and chat, a made-up random key), or [] with clear:true. The test docks are
//                 hidden, as any new server dock, so their pages are never opened (nothing leaves the PC).
//   docks-set-local {port} -> {started, key}   docks.set with the test's own local dock pages
//                 (http://127.0.0.1:<port>/stream/bot/dock/{activity,chat}?key=smokeLocalDockKey()), and those docks
//                 shown, so their pages load: the scan for the key on disk afterwards, and the "denied" page
//   read-shortcut {path} -> {started}   shell.readShortcut through the bridge's own handler (Task 2.8) on a .lnk the
//                 smoke test made; read-shortcut-result -> {done, reply} (reply: {id, result} or {id, error})
//   links         -> {delivered}   certifried-studio links handed to Studio this run (the D01-D03 second-copy check)
//   mic-start {deviceId} -> {started}   mic.start through the bridge's own handler (Task 2.9; the pinned engine sends
//                 it only while Studio's voice commands are on); mic-stop -> {started}   mic.stop the same way
//   mic           -> {frames, states:[{state, reason}]}   mic PCM frames the link took for studio-engine this run, and
//                 every mic.state sent (reason "" for none)
//   sound-play {name, id} -> {started}   sound.play through the bridge's own handler (Task 2.10) of
//                 http://127.0.0.1:<engine port>/sounds/<name> at volume 0 to the default device (name: 1-64 of
//                 [A-Za-z0-9._-]); sound -> {decoded, events:[{event, id, reason}]}   sounds decoded this run and every
//                 sound.started / sound.ended / sound.error sent (reason "" for none)
//   secrets       -> {hashes:[{sha256}]}   SHA-256 (hex, of the UTF-8 text) of every studio-engine token and dock key
//                 the bridge saw this run, for the scan of the config folder after exit
//   probe {helper: true} (Task 2.10b) first turns Studio's controller input on (gamepad:settings), so the engine starts
//                 its input helper; probe-result then also has helper: true/false
//   job {pid}     -> {started}   whether process pid is in studio-engine's job (Task 2.10b, B.6); job-result ->
//                 {done, pid, inJob: 1 yes | 0 no | -1 unknown}
//   launch        -> {started}   shell.launch through the bridge's own handler of Windows' own PING.EXE -n 600
//                 127.0.0.1, hidden (a harmless program that runs for ten minutes and touches nothing but the loopback);
//                 launch-result -> {done, reply} ({id, result:{pid}} or {id, error})
//   diagnostics   -> {started}   Help > Create diagnostics file (Task 3.4), the same code, but the zip goes to
//                 <config root>\diagnostics-smoke (made if missing) instead of the Desktop; diagnostics-result ->
//                 {done, result: {ok, file, error, entries:[{name}]}}
//
// The probe answers through the page title (dock-rules.hpp smokeProbeScript): obs-browser panels have no other way
// back from a page. Nothing here takes a script or an address from the request (docks-set-local takes only a port
// on 127.0.0.1).

#include "docks/studio-docks.hpp"

#include <cstdint>
#include <functional>
#include <memory>

namespace cf {

// True when CF_SMOKE is "1".
bool smokeMode();

struct SmokeActions {
	// Called on obs-websocket's thread: each must hand its work to the Qt thread.
	std::function<void(bool startHelper)> runProbe;
	std::function<void(const nlohmann::json &docksSetParams)> docksSet;
	std::function<void(int port)> docksSetLocal;
	std::function<void(const std::string &path)> readShortcut;
	std::function<void(const std::string &deviceId)> micStart;
	std::function<void()> micStop;
	std::function<void(const std::string &name, const std::string &id)> soundPlay;
	std::function<int()> soundsDecoded;              // any thread
	std::function<void(std::uint32_t pid)> jobHolds; // Task 2.10b: the answer goes to DockSmokeState::job
	std::function<void()> launch;                    // Task 2.10b: the reply goes to DockSmokeState::launch
	std::function<void()> diagnostics;               // Task 3.4: the result goes to DockSmokeState::diagnostics
};

// Made-up dock keys, random for each run (sbk_ + 22 base64url characters, as real ones): the local one is only ever
// sent to the smoke test's own local page; the other one is in docks that are never shown.
const std::string &smokeLocalDockKey();
const std::string &smokeHiddenDockKey();
nlohmann::json testDocksSetLocalParams(int port);

// The fake docks.set params of the docks-set request (clear: an empty list).
nlohmann::json testDocksSetParams(bool clear);

// obs_module_post_load.
void registerSmokeVendor(std::shared_ptr<DockSmokeState> state, SmokeActions actions);

} // namespace cf
