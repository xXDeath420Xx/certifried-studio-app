// certifried-bridge: CertiFried Studio's own plugin. Stage 1 holds the GitHub Releases updater.

#include "updater/updater.hpp"
#include "updater/updates-dialog.hpp"
#include "updater/version.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QMainWindow>
#include <QMessageBox>
#include <QPointer>

#include <filesystem>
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
	return "CertiFried Studio integration: updates from GitHub Releases";
}

namespace {

namespace fs = std::filesystem;

cf::Updater *g_updater = nullptr;
QPointer<cf::UpdatesDialog> g_dialog;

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
void showStartupNotice(const QString &text)
{
	if (text.isEmpty()) {
		return;
	}
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	auto *box = new QMessageBox(QMessageBox::Warning, QStringLiteral("CertiFried updates"), text,
				    QMessageBox::Ok, main);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setTextInteractionFlags(Qt::TextSelectableByMouse);
	box->setModal(false);
	box->setWindowModality(Qt::NonModal);
	box->show();
}

void onFrontendEvent(enum obs_frontend_event event, void *)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		if (g_updater) {
			g_updater->start();
			showStartupNotice(g_updater->takeStartupNotice());
		}
		break;
	case OBS_FRONTEND_EVENT_EXIT:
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

	const auto current = cf::parseVersion(CF_BRIDGE_VERSION);
	if (!current) {
		blog(LOG_WARNING, "[certifried-bridge] version '%s' is not <x.y.z>-cf.<n>; updater off",
		     CF_BRIDGE_VERSION);
		return true;
	}

	fs::path pluginDir, configRoot;
	if (!resolvePaths(pluginDir, configRoot)) {
		blog(LOG_WARNING, "[certifried-bridge] no usable config folder; updater off");
		return true;
	}

	g_updater = new cf::Updater(pluginDir, configRoot, *current);
	obs_frontend_add_tools_menu_item("CertiFried updates…", openUpdatesDialog, nullptr);
	obs_frontend_add_event_callback(onFrontendEvent, nullptr);
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
	// The Updater is deleted on OBS_FRONTEND_EVENT_EXIT while Qt is still running. If that event
	// never came, it is left alone: deleting Qt objects after the application is gone is unsafe.
}
