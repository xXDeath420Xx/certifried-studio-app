// CertiFried performance guard: module entry. Task 3.1 is the core library (src/core), Task 3.2 the read-only probes
// (src/probes/probes.hpp), Task 3.3 the live monitor (monitor.hpp), the "Performance" dock (ui/status-dock.hpp),
// notices (ui/notices.hpp), the fixes and auto mode (fixes.hpp), optional sources (optional-sources.hpp), the
// performance_guard_latest proc handler (ruling R6; JSON schema in core/fix-rules.hpp latestJson) and the smoke
// vendor (smoke-vendor.hpp, CF_SMOKE=1 only).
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

#include "fixes.hpp"
#include "monitor.hpp"
#include "optional-sources.hpp"
#include "probes.hpp"
#include "smoke-vendor.hpp"
#include "ui/notices.hpp"
#include "ui/status-dock.hpp"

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
#include <functional>
#include <memory>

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
// False from OBS_FRONTEND_EVENT_EXIT on: snapshots posted by the worker after that are dropped.
const auto g_uiAlive = std::make_shared<std::atomic<bool>>(true);
std::atomic<bool> g_unloaded{false};

void pinModule()
{
	HMODULE self = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
				reinterpret_cast<LPCWSTR>(&pinModule), &self)) {
		blog(LOG_WARNING, "[performance-guard] could not pin the module in memory");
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

// UI thread: the monitor has a new snapshot.
void onSnapshotReady()
{
	auto snap = g_monitor.take();
	if (!snap) {
		return;
	}
	g_fixes.onSnapshot(*snap);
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
	g_autoAction->setToolTip(QStringLiteral("Applies only the live-safe fixes, one step every 30 seconds while a "
						"problem lasts, and undoes them after 5 minutes without problems."));
	QObject::connect(g_autoAction, &QAction::toggled, menu, [](bool on) {
		try {
			setAuto(on, true);
		} catch (...) {
			blog(LOG_WARNING, "[performance-guard] changing auto-fix failed");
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
			refreshDock();
			break;
		}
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
	proc_handler_add(obs_get_proc_handler(), "void performance_guard_latest(out string json)", procLatest, nullptr);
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
