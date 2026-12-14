// CertiFried performance guard: module entry. Task 3.1 is the core library (src/core), Task 3.2 the read-only probes
// (src/probes/probes.hpp), Task 3.3 the live monitor (monitor.hpp), the "Performance" dock (ui/status-dock.hpp),
// notices (ui/notices.hpp), the fixes and auto mode (fixes.hpp), optional sources (optional-sources.hpp), the
// performance_guard_latest proc handler (ruling R6; JSON schema in core/fix-rules.hpp latestJson), the
// performance_guard_recommend proc handler for the bridge's first-run wizard (Task 4.1, recommendationJson) and the smoke
// vendor (smoke-vendor.hpp, CF_SMOKE=1 only). Task 4.2: the notice when a loaded scene collection uses a module turned off
// in Tools > Plugin Manager (modules.hpp).
//
// Threads: every libobs read runs on the Qt UI thread (the PC facts once, OBS's counters from a 1 s timer), serialised
// with the frontend's video resets; the monitor's worker adds the GPU probes and the Windows checks, analyses, and hands
// each snapshot back to the UI thread, where everything else runs (fixes, dock, notices, menus). The proc handler and
// the smoke vendor may be called from any thread and only read data kept under a mutex, the frontend's atomics and
// libobs's output list.
//
// Lifetime: the module pins itself in memory at load (GET_MODULE_HANDLE_EX_FLAG_PIN). libobs has no way to remove a
// proc handler, and the monitor's worker may still be inside a slow driver call at unload; pinned, neither can ever run
// into unloaded code. Unload stops the worker (waiting at most kUnloadWaitMs) and closes the probes.

#include "elevation.hpp"
#include "fixes.hpp"
#include "modules.hpp"
#include "monitor.hpp"
#include "optional-sources.hpp"
#include "plugins-view.hpp"
#include "probes.hpp"
#include "smoke-vendor.hpp"
#include "ui/notices.hpp"
#include "ui/status-dock.hpp"

#include "../../../shared/elevation.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>

#include <QAction>
#include <QApplication>
#include <QMainWindow>
#include <QMenu>
#include <QMetaObject>
#include <QPointer>
#include <QSignalBlocker>
#include <QTimer>

#include <windows.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

OBS_DECLARE_MODULE()

MODULE_EXPORT const char *obs_module_name(void)
{
	return "CertiFried Performance Guard";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Recommends stream settings for this PC and watches for performance problems.";
}

namespace {

using namespace cf::guard;

constexpr const char *kDockId = "certifried-performance";
constexpr const char *kDockTitle = "Performance";
constexpr const char *kUserSection = "PerformanceGuard";
constexpr const char *kAutoKey = "AutoFixWhileLive";
constexpr DWORD kUnloadWaitMs = 3000;

// Static objects: the module is pinned, so they live until the process ends.
Monitor g_monitor;
FixManager g_fixes;
QPointer<StatusDock> g_dock;              // owned by OBS's dock once added
QPointer<QAction> g_autoAction;           // in OBS's Tools menu
QPointer<QTimer> g_sampleTimer;           // UI thread: reads OBS's counters once a second for the monitor
Notices *g_notices = nullptr;             // made at post_load, deleted at EXIT
std::shared_ptr<GuardSmokeState> g_smoke; // CF_SMOKE=1 only
uint64_t g_samplesShown = 0;
// Task 3.4: GPU priority explanation and the plugins view (UI thread only).
std::filesystem::path g_configRoot; // resolved at load, while the working directory is still the exe folder
struct ElevationView {
	bool elevated = false;
	bool splitTokenAdmin = false; // TokenElevationTypeLimited: a UAC yes elevates this same user (review I3)
	GpuPriority priority = GpuPriority::Absent;
	bool renderLagSeen = false;
	bool pending = false;
	std::string message;
} g_elev;
std::vector<PluginEntry> g_plugins;
// False from OBS_FRONTEND_EVENT_EXIT on: snapshots posted by the worker after that are dropped.
const auto g_uiAlive = std::make_shared<std::atomic<bool>>(true);
std::atomic<bool> g_unloaded{false};
// Task 4.2 (UI thread only): FINISHED_LOADING was seen; the start's disabled-module notice waits for it.
bool g_finishedLoading = false;
std::string g_pendingModuleNotice;

void pinModule()
{
	HMODULE self = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
				reinterpret_cast<LPCWSTR>(&pinModule), &self)) {
		blog(LOG_WARNING, "[performance-guard] could not pin the module in memory");
	}
}

// Task 4.1: the PC facts probed at FINISHED_LOADING, for performance_guard_recommend (any thread).
std::mutex g_factsMutex;
std::optional<PcFacts> g_facts;

// performance_guard_recommend(out string json): any thread. The first-run wizard's "Best settings for this PC"
// (fix-rules.hpp recommendationJson); {"recommendation":null} until the facts are known.
void procRecommend(void *, calldata_t *cd)
{
	try {
		std::optional<PcFacts> facts;
		{
			std::lock_guard<std::mutex> lock(g_factsMutex);
			facts = g_facts;
		}
		const std::string json = facts ? recommendationJson(recommend(*facts)) : recommendationJson(std::nullopt);
		calldata_set_string(cd, "json", json.c_str());
	} catch (...) {
		calldata_set_string(cd, "json", "{\"recommendation\":null}");
	}
}

// performance_guard_latest(out string json): any thread.
void procLatest(void *, calldata_t *cd)
{
	try {
		const std::string json = g_unloaded.load() ? latestJson(std::nullopt, {}) : g_monitor.latestJson();
		calldata_set_string(cd, "json", json.c_str());
	} catch (...) {
		calldata_set_string(cd, "json", "{\"facts\":null,\"findings\":[]}");
	}
}

// Runs fn on the Qt UI thread unless the app is exiting. Exceptions never reach Qt's event loop.
void onUi(std::function<void()> fn)
{
	auto alive = g_uiAlive;
	if (!alive->load() || !qApp) {
		return;
	}
	QMetaObject::invokeMethod(
		qApp,
		[alive, fn = std::move(fn)]() {
			if (!alive->load()) {
				return;
			}
			try {
				fn();
			} catch (...) {
				blog(LOG_WARNING, "[performance-guard] a UI update failed");
			}
		},
		Qt::QueuedConnection);
}

void updateSmoke()
{
	if (!g_smoke) {
		return;
	}
	std::vector<std::pair<std::string, std::string>> buttons;
	for (const FixView &v : g_fixes.views()) {
		buttons.emplace_back(fixId(v.fix), buttonState(v));
	}
	std::lock_guard<std::mutex> lock(g_smoke->mutex);
	g_smoke->dock = !g_dock.isNull();
	g_smoke->samples = g_samplesShown;
	g_smoke->buttons = std::move(buttons);
}

void refreshDock()
{
	if (g_dock) {
		g_dock->update(nullptr);
	}
	updateSmoke();
}

// ---------------------------------------------------------------- Task 3.4: GPU priority, plugins

const char *priorityId(GpuPriority p)
{
	switch (p) {
	case GpuPriority::Success:
		return "success";
	case GpuPriority::FailedNoAdmin:
		return "failed";
	case GpuPriority::Absent:
		return "absent";
	}
	return "absent";
}

std::vector<std::string> crashFlagged()
{
	std::vector<std::string> out;
	for (const PluginEntry &p : g_plugins) {
		if (p.inCrashLog) {
			out.push_back(p.name.empty() ? p.file : p.name + " (" + p.file + ")");
		}
	}
	return out;
}

void showPlugins()
{
	showPluginsDialog(static_cast<QWidget *>(obs_frontend_get_main_window()), g_plugins);
}

void onRestartElevated();

// Fix round 1 (review I1): the bridge's word on an update or rollback queued for this close (proc of certifried-bridge;
// absent: no updater, nothing queued). UI thread.
bool installQueued()
{
	calldata_t cd;
	calldata_init(&cd);
	const bool found = proc_handler_call(obs_get_proc_handler(), "certifried_install_queued", &cd);
	const bool queued = found && calldata_bool(&cd, "queued");
	calldata_free(&cd);
	return queued;
}

// Fix round 1 (review I1): tells the bridge that this close is a Restart elevated hand-off, so its exit-time updater
// starts no installer now (the update stays queued for a later exit). UI thread, right before close().
void announceHandoff()
{
	calldata_t cd;
	calldata_init(&cd);
	if (!proc_handler_call(obs_get_proc_handler(), "certifried_restart_handoff", &cd)) {
		blog(LOG_INFO, "[performance-guard] Restart elevated: no bridge updater to tell");
	}
	calldata_free(&cd);
}

void pushExtras()
{
	DockExtras x;
	x.priority = g_elev.priority;
	x.renderLagSeen = g_elev.renderLagSeen;
	x.elevated = g_elev.elevated;
	x.splitTokenAdmin = g_elev.splitTokenAdmin;
	x.installQueued = installQueued;
	x.restartPending = g_elev.pending;
	x.elevationMessage = g_elev.message;
	x.thirdPartyPlugins = g_plugins.size();
	x.crashFlagged = crashFlagged();
	x.restartElevated = onRestartElevated;
	x.showPlugins = showPlugins;
	if (g_dock) {
		g_dock->setExtras(x);
	}
	if (g_smoke) {
		std::lock_guard<std::mutex> lock(g_smoke->mutex);
		g_smoke->elevation.elevated = g_elev.elevated;
		g_smoke->elevation.gpuPriority = priorityId(g_elev.priority);
		g_smoke->elevation.renderLagSeen = g_elev.renderLagSeen;
		g_smoke->elevation.offer = offerElevation(g_elev.priority, g_elev.renderLagSeen, g_elev.elevated);
		g_smoke->elevation.thirdPartyPlugins = g_plugins.size();
		g_smoke->elevation.crashFlagged = x.crashFlagged.size();
		g_smoke->elevation.thirdPartyFiles.clear();
		for (const PluginEntry &p : g_plugins) {
			if (g_smoke->elevation.thirdPartyFiles.size() < 64) {
				g_smoke->elevation.thirdPartyFiles.push_back(p.file);
			}
		}
	}
}

// The dock's "Restart elevated" (UI thread). Windows' answer comes back on the UI thread; only a started elevated copy
// closes this one, and only while no output is busy. Checked again here with the dock's own rule (review I1/I3): only a
// split-token administrator, never while an output is busy, an update or rollback is queued, or Windows still asks.
void onRestartElevated()
{
	const ElevationOffer o = elevationOffer(g_elev.priority, g_elev.renderLagSeen, g_elev.elevated,
						g_elev.splitTokenAdmin, outputsBusyForReset(), installQueued(),
						g_elev.pending);
	if (!o.button || !o.enabled) {
		pushExtras();
		return;
	}
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	const HWND parent = main ? reinterpret_cast<HWND>(main->winId()) : nullptr;
	const bool started = restartElevated(
		parent, [](std::function<void()> fn) { onUi(std::move(fn)); },
		[](DWORD error) {
			g_elev.pending = false;
			if (error != ERROR_SUCCESS) {
				g_elev.message = restartErrorText(error);
				blog(LOG_INFO,
				     "[performance-guard] Restart elevated: not started (%lu); this copy keeps running",
				     error);
				pushExtras();
				return;
			}
			if (outputsBusyForReset()) {
				g_elev.message =
					"Windows started CertiFried Studio as administrator, but a stream or recording "
					"started in the meantime, so this copy stays open. The new copy waits for it, then "
					"says it did not open and closes again; nothing else changes.";
				blog(LOG_WARNING,
				     "[performance-guard] Restart elevated: an output started meanwhile; this copy "
				     "stays open");
				pushExtras();
				return;
			}
			blog(LOG_INFO,
			     "[performance-guard] Restart elevated: the elevated copy started and waits for this "
			     "one to close; closing");
			g_elev.message = "Closing; CertiFried Studio starts again as administrator.";
			pushExtras();
			announceHandoff();
			if (auto *w = static_cast<QMainWindow *>(obs_frontend_get_main_window())) {
				QMetaObject::invokeMethod(w, "close", Qt::QueuedConnection);
			}
		});
	if (started) {
		g_elev.pending = true;
		g_elev.message = "Windows is asking for permission...";
		blog(LOG_INFO, "[performance-guard] Restart elevated: asking Windows (UAC)");
	}
	pushExtras();
}

void showStartupFacts(GpuPriority priority, const std::set<std::string> &crash);

// FINISHED_LOADING (UI thread): whether this copy is elevated; then, on a worker (file reads only: this run's OBS log,
// at most 1 MiB, and the last 3 crash reports, at most 2 MiB each), the GPU priority line and the modules the crash
// reports name; back on the UI thread, the third-party plugins (obs_enum_modules). The module is pinned, so the detached
// worker can never run into unloaded code; its result is dropped after EXIT (onUi).
void readStartupFacts()
{
	g_elev.elevated = cf_elevation::processElevated();
	g_elev.splitTokenAdmin = cf_elevation::processElevationType() == TokenElevationTypeLimited;
	const std::filesystem::path root = g_configRoot;
	try {
		std::thread([root]() {
			GpuPriority priority = GpuPriority::Absent;
			std::set<std::string> crash;
			try {
				if (!root.empty()) {
					priority = readGpuPriority(root / L"logs");
					crash = recentCrashModules(root / L"crashes");
				}
			} catch (...) {
			}
			onUi([priority, crash]() { showStartupFacts(priority, crash); });
		}).detach();
	} catch (...) {
		blog(LOG_WARNING, "[performance-guard] the startup checks could not run");
	}
}

void showStartupFacts(GpuPriority priority, const std::set<std::string> &crash)
{
	g_elev.priority = priority;
	blog(LOG_INFO, "[performance-guard] graphics priority: %s; running elevated: %s", priorityId(g_elev.priority),
	     g_elev.elevated ? "yes" : "no");
	g_plugins = thirdPartyModules(appFolder(), crash);
	std::string list;
	size_t flagged = 0;
	size_t listed = 0;
	for (const PluginEntry &p : g_plugins) {
		// File names only (a full path holds the Windows user name); the log line stays short.
		if (listed++ < 32) {
			list += (list.empty() ? "" : ", ") + p.file + " (OBS " + p.version +
				(p.inCrashLog ? ", in a crash" : "") + ")";
		}
		flagged += p.inCrashLog ? 1 : 0;
	}
	blog(LOG_INFO, "[performance-guard] third-party plugins: %zu, %zu named in recent crash reports%s%s",
	     g_plugins.size(), flagged, list.empty() ? "" : ": ", list.c_str());
	pushExtras();
}

// UI thread: the monitor has a new snapshot.
void onSnapshotReady()
{
	auto snap = g_monitor.take();
	if (!snap) {
		return;
	}
	g_fixes.onSnapshot(*snap);
	// Task 3.4: frames late to render this run (latched), one condition of the GPU priority explanation.
	if (!g_elev.renderLagSeen) {
		for (const Finding &f : snap->findings) {
			if (f.id == kFindRenderLag) {
				g_elev.renderLagSeen = true;
				pushExtras();
				break;
			}
		}
	}
	if (snap->seq > 0) {
		g_samplesShown = snap->seq;
		if (g_notices) {
			g_notices->post(snap->findings, snap->monoSeconds);
		}
		if (snap->seq % Monitor::kChecksEverySamples == 0) {
			g_monitor.setRecordingPath(recordingPath());
		}
	}
	if (g_dock) {
		g_dock->update(snap);
	}
	updateSmoke();
}

// Task 4.2: the disabled-module notice, shown a moment later so the main window (or the tray icon) is up; never
// blocking, never modal.
void showModuleNoticeLater(const std::string &text)
{
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	if (text.empty() || !main) {
		return;
	}
	QTimer::singleShot(2000, main, [text]() {
		try {
			if (g_uiAlive->load() && g_notices) {
				g_notices->showText(text);
			}
		} catch (...) {
			blog(LOG_WARNING, "[performance-guard] showing the module notice failed");
		}
	});
}

// A scene collection has loaded (at start, before FINISHED_LOADING, and on every switch): one notice per load.
void onCollectionLoaded()
{
	const std::string text = checkDisabledModules();
	if (text.empty()) {
		return;
	}
	if (g_finishedLoading) {
		showModuleNoticeLater(text);
	} else {
		g_pendingModuleNotice = text;
	}
}

void setAuto(bool on, bool save)
{
	g_fixes.setAuto(on);
	if (g_dock) {
		g_dock->setAutoOn(on);
	}
	if (save) {
		if (config_t *cfg = obs_frontend_get_user_config()) {
			config_set_bool(cfg, kUserSection, kAutoKey, on);
			config_save_safe(cfg, "tmp", nullptr);
		}
	}
}

void addToolsMenu(QMainWindow *main)
{
	auto *tools = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction("Performance guard"));
	if (!tools) {
		return;
	}
	auto *menu = new QMenu(QStringLiteral("Performance guard"), main);
	tools->setMenu(menu);
	g_autoAction = menu->addAction(QStringLiteral("Auto-fix while live"));
	g_autoAction->setCheckable(true);
	g_autoAction->setToolTip(QStringLiteral("While live, lowers the stream bitrate and hides the sources you marked "
						"optional, one step every 30 seconds while a problem lasts, and undoes "
						"them after 5 minutes without problems."));
	QObject::connect(g_autoAction, &QAction::toggled, menu, [](bool on) {
		try {
			setAuto(on, true);
		} catch (...) {
			blog(LOG_WARNING, "[performance-guard] changing auto-fix failed");
		}
	});
	// Task 3.4: the plugins view (spec 10.4).
	QAction *plugins = menu->addAction(QStringLiteral("Third-party plugins..."));
	QObject::connect(plugins, &QAction::triggered, menu, []() {
		try {
			showPlugins();
		} catch (...) {
			blog(LOG_WARNING, "[performance-guard] the plugins view could not be opened");
		}
	});
}

void onFrontendEvent(enum obs_frontend_event event, void *)
{
	try {
		// Outputs the frontend is about to start get watched before they start (fix rounds 1-2, I1).
		noteOutputEvent(event);
		switch (event) {
		case OBS_FRONTEND_EVENT_FINISHED_LOADING: {
			// Task 4.2: the start's disabled-module notice (its timer fires after this handler).
			g_finishedLoading = true;
			showModuleNoticeLater(g_pendingModuleNotice);
			g_pendingModuleNotice.clear();
			g_fixes.attach();
			// Default off; read once the user config is loaded.
			config_t *cfg = obs_frontend_get_user_config();
			const bool autoOn = cfg && config_get_bool(cfg, kUserSection, kAutoKey);
			if (g_autoAction) {
				QSignalBlocker block(g_autoAction.data());
				g_autoAction->setChecked(autoOn);
			}
			setAuto(autoOn, false);
			// Everything that reads libobs runs here on the UI thread, serialised with the frontend's video resets
			// (monitor.hpp): which GPU OBS renders on, the PC facts (one "[performance-guard] facts" line), the
			// recording folder, and once a second OBS's counters. The worker only adds the GPU probes and analyses.
			FactsLogExtra extra;
			const ObsAdapter adapter = obsAdapter();
			const PcFacts facts = probeFacts(&extra);
			blog(LOG_INFO, "%s", formatFactsLine(facts, extra).c_str());
			{
				std::lock_guard<std::mutex> lock(g_factsMutex);
				g_facts = facts;
			}
			if (g_monitor.start(facts, adapter, recordingPath(), []() { onUi(onSnapshotReady); })) {
				auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
				g_sampleTimer = new QTimer(main);
				g_sampleTimer->setInterval(Monitor::kSampleMs);
				QObject::connect(g_sampleTimer, &QTimer::timeout, g_sampleTimer, []() {
					try {
						if (g_uiAlive->load()) {
							g_monitor.feed(sampleObsCounters());
							refreshOutputWatch();
						}
					} catch (...) {
						blog(LOG_WARNING, "[performance-guard] reading OBS's counters failed");
					}
				});
				g_sampleTimer->start();
				g_monitor.feed(sampleObsCounters()); // the first reading primes the deltas
				refreshOutputWatch();
			}
			readStartupFacts();
			refreshDock();
			break;
		}
		case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
			try {
				onCollectionLoaded();
			} catch (...) {
				blog(LOG_WARNING, "[performance-guard] the check for modules turned off failed");
			}
			break;
		case OBS_FRONTEND_EVENT_EXIT:
			g_uiAlive->store(false);
			if (g_sampleTimer) {
				g_sampleTimer->stop();
				delete g_sampleTimer.data();
			}
			g_monitor.requestStop();
			g_fixes.detach();
			removeOptionalMenu();
			delete g_notices;
			g_notices = nullptr;
			break;
		case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
			g_fixes.onFrontendEvent(event);
			refreshDock();
			break;
		case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
			g_fixes.onFrontendEvent(event);
			refreshDock();
			break;
		case OBS_FRONTEND_EVENT_STREAMING_STARTING:
		case OBS_FRONTEND_EVENT_RECORDING_STARTING:
		case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTING:
		case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		case OBS_FRONTEND_EVENT_RECORDING_STARTED:
		case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
		case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED:
		case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
		case OBS_FRONTEND_EVENT_VIRTUALCAM_STARTED:
		case OBS_FRONTEND_EVENT_VIRTUALCAM_STOPPED:
			// The not-live fixes' buttons change between "Apply" and "Available after you stop."
			refreshDock();
			break;
		default:
			break;
		}
	} catch (...) {
		blog(LOG_WARNING, "[performance-guard] handling a frontend event failed");
	}
}

} // namespace

bool obs_module_load(void)
{
	pinModule();
	g_configRoot = guardConfigRoot();
	proc_handler_add(obs_get_proc_handler(), "void performance_guard_latest(out string json)", procLatest, nullptr);
	proc_handler_add(obs_get_proc_handler(), "void performance_guard_recommend(out string json)", procRecommend,
			 nullptr);
	obs_frontend_add_event_callback(onFrontendEvent, nullptr);
	g_fixes.addSaveCallback();
	g_fixes.changed = []() {
		refreshDock();
	};
	return true;
}

// After every module has loaded and before OBS restores its dock layout, so the dock's place is restored.
void obs_module_post_load(void)
{
	try {
		auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
		if (!main) {
			return;
		}
		auto *dock = new StatusDock(&g_fixes);
		if (obs_frontend_add_dock_by_id(kDockId, kDockTitle, dock)) {
			g_dock = dock;
		} else {
			blog(LOG_WARNING, "[performance-guard] the Performance dock could not be added");
			delete dock;
		}
		addToolsMenu(main);
		installOptionalMenu(main);
		g_notices = new Notices(main);
		if (smokeMode()) {
			g_smoke = std::make_shared<GuardSmokeState>();
			registerGuardSmokeVendor(g_smoke);
			updateSmoke();
		}
	} catch (...) {
		blog(LOG_WARNING, "[performance-guard] setting up the dock and menus failed");
	}
}

void obs_module_unload(void)
{
	try {
		obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
		g_uiAlive->store(false);
		if (!g_monitor.join(kUnloadWaitMs)) {
			blog(LOG_WARNING,
			     "[performance-guard] the monitor is still busy at exit; leaving it to finish");
		}
		g_unloaded.store(true);
		shutdownProbes();
	} catch (...) {
	}
}
