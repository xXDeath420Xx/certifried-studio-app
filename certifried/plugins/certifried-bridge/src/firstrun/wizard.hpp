#pragma once

// The first-run wizard (Task 4.1, spec 10.3 and 10.4). Rule F01 makes OBSBasic::OBSInit call the proc
// cf_first_run(out bool shown) on the first run, where OBS would open its auto-configuration wizard; the bridge then opens
// this wizard instead. After Setup copied OBS Studio's settings (not a first run for OBS) it opens once at
// FINISHED_LOADING without the OBS copy (firstRunWizardMode); Tools > CertiFried Studio opens it again at any time:
//   1. "Bring over your OBS Studio setup": copy (never move) OBS Studio's settings, with the installer's lists
//      (certifried/shared/obs-import-list.h), and offer the third-party plugins in its program folder.
//   2. "Bring over CertiFried Studio": what Task 2.4's import brought over, through studio-engine's import.electron.
//   3. "Best settings for this PC": the performance guard's recommendation (proc performance_guard_recommend), Apply or
//      Skip; Skip is the default, so nothing is overwritten without this explicit Apply.
//   4. "Recordings": when the copied profile records to plain MP4, offer hybrid MP4.
// Finish backs up the config root (<stamp>-before-first-run, newest 5 kept), copies the chosen plugins, and writes the
// plan (first-run.json). The OBS settings and the profile changes need the app closed (the frontend writes user.ini,
// global.ini and the scene collection while it closes), so they are applied at OBS_FRONTEND_EVENT_EXIT, after OBS saved
// everything, and OBS's own restart (proc certifried_restart_app, rule F02) brings the app back with them. The restart
// is asked for once every browser widget's queued making ran on CEF's thread (docks/browser-settle.hpp, Task 4.4a: a
// browser dock deleted before that crashed the app at the close). The browser dock profile is copied at the next
// start, before the browser runs. A summary shows once after that.
//
// CF_SMOKE_WIZARD=accept-all (CI): the wizard answers every page with its "yes" (copy, every plugin, Apply, hybrid MP4;
// the canvas checkbox stays off) and finishes by itself; CF_SMOKE_OBS_PROGRAM_DIR and CF_SMOKE_PLUGIN_TARGET then stand
// for OBS Studio's program folder and the plugin folder. Without CF_SMOKE_WIZARD those two are ignored. Task 4.4a: at
// Finish it also opens two tabbed test docks on a local page that never answers while CEF's thread is kept busy for
// 3 s and restarts at once, so the close begins while the docks' browsers are still queued (the owner's crash).
//
// Qt UI thread only, except where noted.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace cf::firstrun {

struct Context {
	std::filesystem::path configRoot; // absolute
	std::filesystem::path appDir;     // <app>: bin\64bit\certifried-studio.exe is in it
	bool portable = false;
	// studio-engine's request (Supervisor::request); empty when this build has no engine. `done` runs on another thread.
	std::function<bool(const std::string &method, const nlohmann::json &params,
			   std::function<void(bool ok, const nlohmann::json &value)> done)>
		engineRequest;
	// Called at the close when OBS Studio's settings (and so its user.ini dock layout) were copied: the bridge forgets
	// where its docks were placed, so the next start places them as on a first start (fix round 1).
	std::function<void()> settingsCopied;
	// CF_SMOKE_WIZARD=accept-all only (Task 4.4a): Docks::openSmokeDocks.
	std::function<bool(const std::string &url, std::uint32_t busyMs,
			   std::function<void(bool busy, int docks, bool tabbed)> then)>
		smokeDocks;
};

// obs_module_load: registers cf_first_run, and does what the last run left for this start before the browser runs
// (OBS Studio's browser dock profile).
void onModuleLoad(Context ctx);
// OBS_FRONTEND_EVENT_FINISHED_LOADING: the summary of the last run's import, once.
void onFinishedLoading();
// OBS_FRONTEND_EVENT_EXIT, after the bridge's own saves: the plan made in this session, if any. Blocks while it copies.
void onExit();
// Tools > CertiFried Studio > "Run the first-run wizard again": the whole wizard, at any time (fix round 1).
void openFromMenu();

} // namespace cf::firstrun
