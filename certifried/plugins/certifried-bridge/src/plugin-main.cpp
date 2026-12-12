// certifried-bridge: CertiFried Studio's own plugin: the GitHub Releases updater (stage 1), studio-engine, Studio's
// engine, supervised in a job object and linked over stdio (Task 2.6, engine/supervisor.hpp), and Studio's dock, the
// CertiFried server docks and Studio's tray items (Task 2.7, docks/studio-docks.hpp, tray/tray-items.hpp).

#include "docks/dock-rules.hpp"
#include "docks/studio-docks.hpp"
#include "engine/host-link.hpp"
#include "engine/host-methods.hpp"
#include "engine/host-shell.hpp"
#include "engine/supervisor.hpp"
#include "smoke/smoke-vendor.hpp"
#include "tray/tray-items.hpp"
#include "tray/tray-rules.hpp"
#include "updater/updater.hpp"
#include "updater/updates-dialog.hpp"
#include "updater/version.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>

#include <QCoreApplication>
#include <QMainWindow>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#ifndef CF_BRIDGE_VERSION
#error "CF_BRIDGE_VERSION must be defined by CMake (the app version, e.g. 33.0.3-cf.4)"
#endif

OBS_DECLARE_MODULE()

MODULE_EXPORT const char *obs_module_name(void)
{
	return "CertiFried Bridge";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "CertiFried Studio integration: updates from GitHub Releases, and Studio's engine";
}

namespace {

namespace fs = std::filesystem;

cf::Updater *g_updater = nullptr;
QPointer<cf::UpdatesDialog> g_dialog;

fs::path g_configRoot;
fs::path g_pluginDir; // <config root>\plugin_config\certifried-bridge
// The engine's requests, by method. Tasks 2.7-2.10 register handlers; anything else answers 'unknown_method'.
cf::HostMethods g_hostMethods;
std::shared_ptr<cf::ShellWorker> g_shell; // shell.open / shell.launch run here, outside the engine's job
std::unique_ptr<cf::Supervisor> g_engine;
// The engine's last status ("Studio is starting…", "…restarting…"); the Studio dock shows its text meanwhile.
cf::EngineStatus g_engineStatus;
// Task 2.7. Made at obs_module_post_load (docks) and at the first tray.set (tray). Qt thread only.
std::unique_ptr<cf::Docks> g_docks;
std::unique_ptr<cf::TrayItems> g_tray;
std::shared_ptr<cf::DockSmokeState> g_smoke; // CF_SMOKE=1 only
// The CertiFried dock pages found in this app's own user.ini ExtraBrowserDocks at start (their addresses hold a dock
// key; memory only). Studio asks for them (docks.imported) and names the ones it took (docks.importDone).
std::vector<cf::ServerDock> g_importedDocks;

std::set<std::string> g_unhandledLogged;
// False from OBS_FRONTEND_EVENT_EXIT on: work posted by the engine's threads is then dropped.
const auto g_uiAlive = std::make_shared<std::atomic<bool>>(true);

// Runs fn on the Qt thread (the supervisor's callbacks come from its own threads).
void onUi(std::function<void()> fn)
{
	auto alive = g_uiAlive;
	QMetaObject::invokeMethod(
		qApp,
		[alive, fn = std::move(fn)]() {
			if (!alive->load()) {
				return;
			}
			// An exception must never reach Qt's event loop (that would end OBS).
			try {
				fn();
			} catch (...) {
				blog(LOG_WARNING, "[certifried-bridge] handling a studio-engine message failed");
			}
		},
		Qt::QueuedConnection);
}

void openUpdatesDialog(void *)
{
	if (!g_updater) {
		return;
	}
	if (!g_dialog) {
		auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
		g_dialog = new cf::UpdatesDialog(g_updater, main);
	}
	g_dialog->show();
	g_dialog->raise();
	g_dialog->activateWindow();
}

// R29: an update or rollback started at the last exit did not install. Truly non-modal (not
// open(), which is window-modal), so the main window stays usable: the owner may be live.
// Also used for the engine's notices and errors.
void showNotice(const QString &title, const QString &text)
{
	if (text.isEmpty()) {
		return;
	}
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	auto *box = new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::Ok, main);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setTextInteractionFlags(Qt::TextSelectableByMouse);
	box->setModal(false);
	box->setWindowModality(Qt::NonModal);
	box->show();
}

void showStartupNotice(const QString &text)
{
	showNotice(QStringLiteral("CertiFried updates"), text);
}

// <app>\bin\64bit\certifried-studio.exe -> <app>\studio-engine; userData and logs under the config root.
cf::EngineConfig engineConfig()
{
	cf::EngineConfig cfg;
	cfg.hostExe = fs::path(QCoreApplication::applicationFilePath().toStdWString()).make_preferred();
	cfg.engineDir = cfg.hostExe.parent_path().parent_path().parent_path() / L"studio-engine";
	cfg.userData = g_configRoot / L"studio";
	cfg.logsDir = g_configRoot / L"logs";
	cfg.wsConfig = g_configRoot / L"plugin_config" / L"obs-websocket" / L"config.json";
	cfg.appVersion = CF_BRIDGE_VERSION;
	return cfg;
}

// A web link a dock page opened: the person's browser, through shell.open's rules and worker. Each dock lets at most
// one through per 2 s (DockPage's own gate).
void openExternal(const std::string &url)
{
	g_hostMethods.dispatch("shell.open", nlohmann::json{{"target", url}}, cf::Reply());
}

// The CertiFried docks among this app's own custom browser docks (user.ini [BasicWindow] ExtraBrowserDocks, e.g.
// imported from OBS): their titles and addresses are kept in memory for Studio (docks.imported), so the app reuses
// that dock key instead of making a new one. Studio names exactly the entries it took (docks.importDone); the bridge
// remembers them in docks.json as hashes (dockEntryHash: never the addresses, which hold the key) and takes exactly
// those out of the list:
//   - at the clean exit (OBS_FRONTEND_EVENT_EXIT comes after OBSBasic::closeEvent's saveAll(), which writes
//     ExtraBrowserDocks from OBS's own list: frontend/widgets/OBSBasic.cpp:1874 saveAll() -> :1755
//     SaveExtraBrowserDocks(), then :1897 OnEvent(OBS_FRONTEND_EVENT_EXIT)), and
//   - at the next start, in obs_module_post_load, when the app did not exit cleanly: post_load runs inside
//     App()->loadAppModules() (OBSBasic.cpp:929; PluginManager.cpp:113 obs_post_load_modules()), before OBSInit loads
//     the custom docks (OBSBasic.cpp:1107 LoadExtraBrowserDocks()).
// The remembered list is cleared once that is done. Only this app's config is read or changed, never stock OBS's.
void removeTakenDocks(bool save)
{
	if (!g_docks || g_docks->memory().removeFromUserIni.empty()) {
		return;
	}
	config_t *cfg = obs_frontend_get_user_config();
	const char *raw = cfg ? config_get_string(cfg, "BasicWindow", "ExtraBrowserDocks") : nullptr;
	const cf::RemovedDocks rm = cf::removeHashedDocks(raw ? raw : "", g_docks->memory().removeFromUserIni);
	if (rm.removed) {
		config_set_string(cfg, "BasicWindow", "ExtraBrowserDocks", rm.remaining.c_str());
		if (save) {
			config_save_safe(cfg, "tmp", nullptr);
		}
		blog(LOG_INFO,
		     "[certifried-bridge] took %d CertiFried docks out of this app's custom browser docks (built in)",
		     rm.removed);
	}
	g_docks->memory().removeFromUserIni.clear();
	g_docks->saveMemory();
}

void readImportedDocks()
{
	config_t *cfg = obs_frontend_get_user_config();
	const char *raw = cfg ? config_get_string(cfg, "BasicWindow", "ExtraBrowserDocks") : nullptr;
	if (!raw || !*raw) {
		return;
	}
	g_importedDocks = cf::takeCertiFriedDocks(raw).docks;
	if (!g_importedDocks.empty()) {
		blog(LOG_INFO, "[certifried-bridge] found %d CertiFried docks among this app's custom browser docks",
		     (int)g_importedDocks.size());
	}
}

// Task 2.7's host methods (Qt thread): tray.set, docks.set, docks.imported, docks.importDone, window.show.
void addDockMethods()
{
	g_hostMethods.add("tray.set", [](const nlohmann::json &params, cf::Reply reply) {
		std::vector<cf::TrayItem> items;
		const std::string why = cf::parseTraySet(params, items);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		if (!g_tray) {
			g_tray = std::make_unique<cf::TrayItems>([](const std::string &id) {
				if (g_engine) {
					g_engine->sendEvent("tray.click", nlohmann::json{{"id", id}});
				}
			});
			g_tray->setEngineRunning(g_engineStatus.state == cf::EngineState::Ready);
		}
		g_tray->set(items);
		if (g_smoke) {
			std::lock_guard<std::mutex> lock(g_smoke->mutex);
			g_smoke->trayLabels.clear();
			for (const cf::TrayItem &item : items) {
				g_smoke->trayLabels.push_back(item.label);
			}
			g_smoke->trayPlace = g_tray->place();
		}
		reply.ok(nlohmann::json::object());
	});
	g_hostMethods.add("docks.set", [](const nlohmann::json &params, cf::Reply reply) {
		std::vector<cf::ServerDock> docks;
		std::string notice;
		const std::string why = cf::parseDocksSet(params, docks, &notice);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		if (g_docks) {
			g_docks->setServerDocks(docks, notice);
		}
		reply.ok(nlohmann::json::object());
	});
	// The CertiFried dock pages from this app's user.ini (readImportedDocks): [{id, title, url}], or [].
	g_hostMethods.add("docks.imported", [](const nlohmann::json &, cf::Reply reply) {
		nlohmann::json docks = nlohmann::json::array();
		for (const cf::ServerDock &d : g_importedDocks) {
			docks.push_back({{"id", d.id}, {"title", d.title}, {"url", d.url}});
		}
		reply.ok(nlohmann::json{{"docks", docks}});
	});
	// Studio uses their key: exactly the entries it names (and that were offered) leave the custom browser docks at
	// exit. Anything else stays.
	g_hostMethods.add("docks.importDone", [](const nlohmann::json &params, cf::Reply reply) {
		std::vector<std::pair<std::string, std::string>> taken;
		const std::string why = cf::parseImportDone(params, taken);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		if (g_docks) {
			auto &pending = g_docks->memory().removeFromUserIni;
			for (const auto &t : taken) {
				const bool offered = std::any_of(g_importedDocks.begin(), g_importedDocks.end(),
								 [&](const cf::ServerDock &d) {
									 return d.title == t.first && d.url == t.second;
								 });
				const std::string hash = cf::dockEntryHash(t.first, t.second);
				if (offered && std::find(pending.begin(), pending.end(), hash) == pending.end()) {
					pending.push_back(hash);
				}
			}
			g_docks->saveMemory(); // kept until removed: a crash before the clean exit removes them at the next start
		}
		reply.ok(nlohmann::json::object());
	});
	g_hostMethods.add("window.show", [](const nlohmann::json &, cf::Reply reply) {
		if (g_docks) {
			g_docks->showStudio();
		}
		reply.ok(nlohmann::json::object());
	});
}

void startEngine()
{
	if (g_engine || g_configRoot.empty()) {
		return;
	}
	cf::EngineConfig cfg = engineConfig();
	try {
		blog(LOG_INFO, "[certifried-bridge] Studio data: %s", cfg.userData.u8string().c_str());
	} catch (...) {
	}
	if (!cf::Supervisor::filesPresent(cfg)) {
		blog(LOG_INFO, "[certifried-bridge] this build has no studio-engine; Studio stays off");
		return;
	}

	cf::Supervisor::Callbacks cb;
	cb.status = [](const cf::EngineStatus &status) {
		onUi([status]() {
			if (!status.text.empty() && status.text != g_engineStatus.text) {
				blog(LOG_INFO, "[certifried-bridge] %s", status.text.c_str());
			}
			g_engineStatus = status;
			if (g_docks) {
				g_docks->engineStatus(status);
			}
			if (g_tray) {
				g_tray->setEngineRunning(status.state == cf::EngineState::Ready);
			}
		});
	};
	cb.ready = [](int port, const std::string &token) {
		onUi([port, token]() {
			if (g_docks) {
				g_docks->engineReady(port, token);
			}
		});
	};
	cb.request = [](const std::string &method, const nlohmann::json &params, cf::Reply reply) {
		onUi([method, params, reply]() {
			if (!g_hostMethods.dispatch(method, params, reply) && g_unhandledLogged.insert(method).second) {
				blog(LOG_INFO,
				     "[certifried-bridge] studio-engine asked for '%s', which this build does not handle yet",
				     method.c_str());
			}
		});
	};
	cb.event = [](const std::string &event, const nlohmann::json &data) {
		if (event == "dialog.error") {
			const cf::DialogError d = cf::parseDialogError(data); // type-checked; never throws
			const QString title = QString::fromStdString(d.title);
			const QString content = QString::fromStdString(d.content);
			onUi([title, content]() { showNotice(title, content); });
		}
	};
	cb.notice = [](const std::string &text) {
		const QString t = QString::fromStdString(text);
		onUi([t]() { showNotice(QStringLiteral("CertiFried Studio"), t); });
	};

	g_shell = cf::addShellMethods(g_hostMethods);
	addDockMethods();
	// The engine asking the app to quit as a whole. Studio's tray "Quit" is not shown in the app (ruling R9: the app's
	// own Exit quits), so the app says no. An engine that exits 0 on its own is still restarted.
	g_hostMethods.add("app.quit", [](const nlohmann::json &, cf::Reply reply) {
		blog(LOG_INFO, "[certifried-bridge] studio-engine asked the app to quit; not supported yet");
		reply.ok(nlohmann::json{{"ok", false}, {"code", "not_supported"}});
	});

	g_engine = std::make_unique<cf::Supervisor>(std::move(cfg), std::move(cb));
	g_engine->start();
}

// host.quit, up to 5 s for the engine to exit, then its job is closed. Blocks the Qt thread for that long at most.
void stopEngine(std::chrono::milliseconds grace)
{
	g_uiAlive->store(false);
	if (g_engine) {
		g_engine->stop(grace);
		g_engine.reset();
	}
	cf::stopShellWorker(g_shell);
	g_shell.reset();
}

void onFrontendEvent(enum obs_frontend_event event, void *)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		if (g_updater) {
			g_updater->start();
			showStartupNotice(g_updater->takeStartupNotice());
		}
		if (g_docks) {
			g_docks->finishedLoading();
		}
		startEngine();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		// After OBS saved its custom browser docks (saveAll): the CertiFried ones Studio took are taken out.
		removeTakenDocks(true);
		// The docks' browsers close while CEF still runs; the tray submenu goes with the menus.
		if (g_tray) {
			g_tray->close();
			g_tray.reset();
		}
		if (g_docks) {
			g_docks->close();
			g_docks.reset();
		}
		// Before the updater: an update started at exit replaces studio-engine's files.
		stopEngine(cf::Supervisor::kQuitGrace);
		if (g_dialog) {
			delete g_dialog.data();
		}
		if (g_updater) {
			g_updater->onExit();
			delete g_updater;
			g_updater = nullptr;
		}
		break;
	default:
		break;
	}
}

// obs_module_config_path("") is <root>/plugin_config/certifried-bridge/; the config root is two
// levels above it (also right in portable mode).
bool resolvePaths(fs::path &pluginDir, fs::path &configRoot)
{
	char *raw = obs_module_config_path("");
	if (!raw) {
		return false;
	}
	std::string s(raw);
	bfree(raw);

	while (!s.empty() && (s.back() == '/' || s.back() == '\\')) {
		s.pop_back();
	}
	if (s.empty()) {
		return false;
	}

	pluginDir = fs::u8path(s);
	configRoot = pluginDir.parent_path().parent_path();
	if (configRoot.empty()) {
		return false;
	}

	std::error_code ec;
	fs::create_directories(pluginDir, ec);
	return !ec;
}

} // namespace

bool obs_module_load(void)
{
	blog(LOG_INFO, "[certifried-bridge] loaded %s", CF_BRIDGE_VERSION);

	fs::path pluginDir, configRoot;
	if (!resolvePaths(pluginDir, configRoot)) {
		blog(LOG_WARNING, "[certifried-bridge] no usable config folder; updater and Studio off");
		return true;
	}
	// In portable mode the config path is relative to the exe folder (OBS's "../../config"); studio-engine needs an
	// absolute userData. The working directory is still the exe folder here.
	std::error_code ec;
	g_configRoot = fs::weakly_canonical(fs::absolute(configRoot, ec), ec);
	if (ec || !g_configRoot.is_absolute()) {
		blog(LOG_WARNING, "[certifried-bridge] the config folder could not be made absolute; Studio off");
		g_configRoot.clear();
	}
	if (!g_configRoot.empty()) {
		g_pluginDir = g_configRoot / L"plugin_config" / L"certifried-bridge";
	}
	obs_frontend_add_event_callback(onFrontendEvent, nullptr);

	const auto current = cf::parseVersion(CF_BRIDGE_VERSION);
	if (!current) {
		blog(LOG_WARNING, "[certifried-bridge] version '%s' is not <x.y.z>-cf.<n>; updater off",
		     CF_BRIDGE_VERSION);
		return true;
	}

	g_updater = new cf::Updater(pluginDir, configRoot, *current);
	obs_frontend_add_tools_menu_item("CertiFried updates…", openUpdatesDialog, nullptr);
	return true;
}

// After every module has loaded and before OBS restores its dock layout (frontend/plugin-manager/PluginManager.cpp,
// then OBSBasic::OBSInit's restoreState): the docks must exist by then for their place to be restored.
void obs_module_post_load(void)
{
	if (g_pluginDir.empty()) {
		return;
	}
	if (cf::smokeMode()) {
		g_smoke = std::make_shared<cf::DockSmokeState>();
	}
	cf::Docks::Setup setup;
	setup.memoryFile = g_pluginDir / L"docks.json";
	setup.obsBrowserDir = g_configRoot / L"plugin_config" / L"obs-browser";
	setup.studio = cf::Supervisor::filesPresent(engineConfig());
	setup.openExternal = openExternal;
	setup.reconnect = []() {
		if (g_engine) {
			g_engine->sendEvent("docks.reconnect", nlohmann::json::object());
		}
	};
	setup.smoke = g_smoke;
	g_docks = std::make_unique<cf::Docks>(std::move(setup));
	// Taken in an earlier run that did not exit cleanly: out before OBS loads its custom docks (OBS writes the list
	// back at exit, so no save is needed here).
	removeTakenDocks(false);
	readImportedDocks();
	if (g_smoke) {
		cf::SmokeActions actions;
		actions.runProbe = []() {
			onUi([]() {
				if (g_docks) {
					g_docks->runSmokeProbe();
				}
			});
		};
		// Through the same handler the engine's docks.set reaches (the pinned engine does not send it yet).
		actions.docksSet = [](const nlohmann::json &params) {
			onUi([params]() { g_hostMethods.dispatch("docks.set", params, cf::Reply()); });
		};
		actions.docksSetLocal = [](int port) {
			onUi([port]() {
				g_hostMethods.dispatch("docks.set", cf::testDocksSetLocalParams(port), cf::Reply());
				if (g_docks) {
					g_docks->showServerDock("activity");
					g_docks->showServerDock("chat");
				}
			});
		};
		cf::registerSmokeVendor(g_smoke, std::move(actions));
	}
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
	// Normally gone at OBS_FRONTEND_EVENT_EXIT. If that never came, Qt may already be gone: never delete them now.
	(void)g_docks.release();
	(void)g_tray.release();
	// Normally already stopped at OBS_FRONTEND_EVENT_EXIT. If that never came, close the job now.
	stopEngine(std::chrono::milliseconds(0));
	// The Updater is deleted on OBS_FRONTEND_EVENT_EXIT while Qt is still running. If that event
	// never came, it is left alone: deleting Qt objects after the application is gone is unsafe.
}
