// certifried-bridge: CertiFried Studio's own plugin: the GitHub Releases updater (stage 1) and studio-engine, Studio's
// engine, supervised in a job object and linked over stdio (Task 2.6, engine/supervisor.hpp).

#include "engine/host-link.hpp"
#include "engine/host-methods.hpp"
#include "engine/host-shell.hpp"
#include "engine/supervisor.hpp"
#include "updater/updater.hpp"
#include "updater/updates-dialog.hpp"
#include "updater/version.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QCoreApplication>
#include <QMainWindow>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>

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
// The engine's requests, by method. Tasks 2.7-2.10 register handlers; anything else answers 'unknown_method'.
cf::HostMethods g_hostMethods;
std::shared_ptr<cf::ShellWorker> g_shell; // shell.open / shell.launch run here, outside the engine's job
std::unique_ptr<cf::Supervisor> g_engine;
// What the Studio dock (Task 2.7) shows while the engine is not ready: "Studio is starting…", "…restarting…".
cf::EngineStatus g_engineStatus;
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
void startEngine()
{
	if (g_engine || g_configRoot.empty()) {
		return;
	}
	cf::EngineConfig cfg;
	cfg.hostExe = fs::path(QCoreApplication::applicationFilePath().toStdWString()).make_preferred();
	cfg.engineDir = cfg.hostExe.parent_path().parent_path().parent_path() / L"studio-engine";
	cfg.userData = g_configRoot / L"studio";
	cfg.logsDir = g_configRoot / L"logs";
	cfg.wsConfig = g_configRoot / L"plugin_config" / L"obs-websocket" / L"config.json";
	cfg.appVersion = CF_BRIDGE_VERSION;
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
	// The engine asking the app to quit as a whole (Studio's tray "Quit"). Task 2.7 decides what the tray does; until
	// then the app says no. An engine that exits 0 on its own is still restarted.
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
		startEngine();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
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

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
	// Normally already stopped at OBS_FRONTEND_EVENT_EXIT. If that never came, close the job now.
	stopEngine(std::chrono::milliseconds(0));
	// The Updater is deleted on OBS_FRONTEND_EVENT_EXIT while Qt is still running. If that event
	// never came, it is left alone: deleting Qt objects after the application is gone is unsafe.
}
