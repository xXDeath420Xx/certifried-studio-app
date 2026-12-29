// certifried-bridge: CertiFried Studio's own plugin: the GitHub Releases updater (stage 1), studio-engine, Studio's
// engine, supervised in a job object and linked over stdio (Task 2.6, engine/supervisor.hpp), Studio's dock, the
// CertiFried server docks and Studio's tray items (Task 2.7, docks/studio-docks.hpp, tray/tray-items.hpp), and the
// native services Studio's Electron features need (Task 2.8, services/): file dialogs, automation questions, the
// clipboard, shortcut files, global hotkeys, start with Windows, and certifried-studio:// links; and voice commands'
// microphone, an OBS audio source tapped as 16 kHz mono PCM16 (Task 2.9, audio/mic-tap.hpp); and Studio's sounds and
// PC feedback tones, played natively on the chosen Windows output device (Task 2.10, audio/sound-player.hpp); and
// obs-websocket's config.json, the server on with a password, 127.0.0.1 only unless the person allows other devices
// (Task 2.11, services/ws-config.hpp; rules W01, W02); and the first-run wizard (Task 4.1, firstrun/wizard.hpp; rule
// F01); and headless Veyra, supervised for the "Veyra (enhanced capture)" sources (Task 5.4, veyra/veyra-host.hpp;
// proc handlers certifried_veyra_ensure and certifried_veyra_info; Tools > CertiFried Studio > "Veyra folder..."); and
// what the app's picture is used for (services/app-use.hpp; the proc handler certifried_app_use and the global signal
// certifried_app_use_changed), so Veyra rests while nobody sees it.

#include "audio/mic-tap.hpp"
#include "audio/sound-player.hpp"
#include "docks/dock-rules.hpp"
#include "docks/studio-docks.hpp"
#include "engine/host-link.hpp"
#include "engine/host-methods.hpp"
#include "engine/host-shell.hpp"
#include "engine/supervisor.hpp"
#include "firstrun/import-files.hpp"
#include "firstrun/wizard.hpp"
#include "services/app-use.hpp"
#include "services/clipboard.hpp"
#include "services/diagnostics.hpp"
#include "services/dialogs.hpp"
#include "services/hotkeys.hpp"
#include "services/link-pipe.hpp"
#include "services/login-item.hpp"
#include "services/prompt-dialog.hpp"
#include "services/service-rules.hpp"
#include "services/shortcut.hpp"
#include "services/win-text.hpp"
#include "services/ws-config.hpp"
#include "smoke/smoke-vendor.hpp"
#include "tray/tray-items.hpp"
#include "tray/tray-rules.hpp"
#include "updater/updater.hpp"
#include "updater/updates-dialog.hpp"
#include "updater/version.hpp"
#include "veyra/veyra-host.hpp"
#include "wake/wake-config.hpp"
#include "wake/wake-switch.hpp"

#include "path-rules.hpp" // certifried/shared (Task 3.4)

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>

#define CF_OUTPUT_BUSY_LIBOBS
#define CF_OUTPUT_BUSY_FRONTEND
#include "output-busy.hpp" // certifried/shared (Task 3.3); after obs.h and obs-frontend-api.h

#include <QAction>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <shellapi.h>
#include <shlobj.h>
#include <string>
#include <thread>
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
std::shared_ptr<cf::ShellWorker> g_shell; // the shell.* host methods run here, outside the engine's job
std::unique_ptr<cf::Supervisor> g_engine;
// The engine's last status ("Studio is starting…", "…restarting…"); the Studio dock shows its text meanwhile.
cf::EngineStatus g_engineStatus;
// Task 2.7. Made at obs_module_post_load (docks) and at the first tray.set (tray). Qt thread only.
std::unique_ptr<cf::Docks> g_docks;
std::unique_ptr<cf::TrayItems> g_tray;
// Tools -> "CertiFried Studio": one submenu, shared by the websocket switch (Task 2.11) and, when there is no tray icon,
// Studio's tray items (Task 2.7). Parented to the main window. Qt thread only.
QPointer<QMenu> g_toolsMenu;
QMenu *toolsMenu();
std::shared_ptr<cf::DockSmokeState> g_smoke; // CF_SMOKE=1 only
// The CertiFried dock pages found in this app's own user.ini ExtraBrowserDocks at start (their addresses hold a dock
// key; memory only). Studio asks for them (docks.imported) and names the ones it took (docks.importDone).
std::vector<cf::ServerDock> g_importedDocks;

// Task 5.4: headless Veyra's supervisor, made in obs_module_load. Never deleted (the Veyra sources' worker threads may
// still call its procs while OBS shuts down); stop() at OBS_FRONTEND_EVENT_EXIT ends the child and makes every later
// call answer "off".
cf::veyra::VeyraHost *g_veyra = nullptr;
void stopVeyraHost();

// What the app's picture is used for, for the proc (any thread). The watcher is made in obs_module_load, after g_veyra,
// and ends at OBS_FRONTEND_EVENT_EXIT; the proc keeps the last answer. Qt thread, except the two flags.
std::unique_ptr<cf::AppUse> g_appUse;
std::atomic<bool> g_pictureGoesOut{false};
std::atomic<bool> g_pictureOnScreen{false};

// Task 2.8. Made in startEngine (prompts, hotkeys) and obs_module_load (the link pipe). Qt thread only, except that
// the hotkeys and the pipe call back from their own threads (through onUi).
std::unique_ptr<cf::Prompts> g_prompts;
std::unique_ptr<cf::GlobalHotkeys> g_hotkeys;
std::unique_ptr<cf::LinkPipe> g_linkPipe;
// A certifried-studio:// link that arrived while studio-engine was not ready (or the one the app was started with):
// handed over at the next engine.ready. Only the latest is kept.
std::string g_pendingLink;

// Task 2.9. Made once in startEngine; never deleted (mic-tap.hpp). Its callbacks run on its own worker thread.
cf::MicTap *g_mic = nullptr;
// Task 2.10. Made once in startEngine; never deleted (its methods hold a reference to it; shutdown() at exit stops it).
// Its callbacks run on its own threads.
cf::SoundPlayer *g_sound = nullptr;

// Wake-to-open: the voice mic as wake.json last gave it to the listener (Windows endpoint and name), so the file can be
// written again at the close, when OBS's sources are already gone. Qt thread only.
struct WakeMic {
	bool known = false;
	std::string endpointId = cf::kWakeDefaultEndpoint;
	std::string deviceName;
};
WakeMic g_wakeMic;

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

std::wstring appExe();
bool portableMode();

// Final review m4: an output runs (stream, recording, replay buffer, virtual camera), or the frontend says a stream is
// being prepared (proc certifried_frontend_busy, rule G01; without it the four outputs alone decide). Qt UI thread.
bool outputsBusyNow()
{
	if (obs_frontend_streaming_active() || obs_frontend_recording_active() || obs_frontend_replay_buffer_active() ||
	    obs_frontend_virtualcam_active()) {
		return true;
	}
	calldata_t cd;
	calldata_init(&cd);
	const bool found = proc_handler_call(obs_get_proc_handler(), "certifried_frontend_busy", &cd);
	const bool busy = found && calldata_bool(&cd, "busy");
	calldata_free(&cd);
	return busy;
}

// Task 4.3: Electron Studio's uninstaller was started from the updates dialog. Its uninstall removes the
// certifried-studio:// link registration it made, so once it is gone (checked every 2 s, for at most 5 minutes) the
// links are put back on this app by the start-time rule (registerLinksAtStart: installed copies only, and only when
// Electron Studio is no longer installed). The timer is a child of the updater, which is deleted at
// OBS_FRONTEND_EVENT_EXIT, so it never outlives the plugin.
void watchElectronRemoval()
{
	if (!g_updater) {
		return;
	}
	auto *timer = new QTimer(g_updater);
	const auto started = std::chrono::steady_clock::now();
	timer->setInterval(2000);
	QObject::connect(timer, &QTimer::timeout, timer, [timer, started]() {
		try {
			if (!cf::electronStudioInstalled(cf::readLinkCommand())) {
				timer->stop();
				timer->deleteLater();
				blog(LOG_INFO, "[certifried-bridge] Electron CertiFried Studio: removed");
				cf::registerLinksAtStart(appExe(), portableMode());
				return;
			}
			if (std::chrono::steady_clock::now() - started > std::chrono::minutes(5)) {
				timer->stop();
				timer->deleteLater();
				blog(LOG_INFO,
				     "[certifried-bridge] Electron CertiFried Studio: still installed after 5 minutes; the "
				     "links are checked again at the next start");
			}
		} catch (...) {
			timer->stop();
			timer->deleteLater();
			blog(LOG_WARNING, "[certifried-bridge] Electron CertiFried Studio: the removal check failed");
		}
	});
	timer->start();
}

void openUpdatesDialog(void *)
{
	if (!g_updater) {
		return;
	}
	if (!g_dialog) {
		auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
		g_dialog = new cf::UpdatesDialog(g_updater, main, []() { watchElectronRemoval(); });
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

// The app's exe, as Windows names it (for the login item and the link registration).
std::wstring appExe()
{
	return QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
}

// Portable when the config root is not %APPDATA%\certifried-studio-app (OBS's portable mode keeps it next to the app).
bool portableMode()
{
	PWSTR roaming = nullptr;
	bool portable = true;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, nullptr, &roaming))) {
		std::error_code ec;
		const fs::path installed = fs::weakly_canonical(fs::path(roaming) / L"certifried-studio-app", ec);
		portable = ec || _wcsicmp(installed.c_str(), g_configRoot.c_str()) != 0;
	}
	CoTaskMemFree(roaming);
	return portable;
}

// ---------------------------------------------------------------- Wake-to-open: wake.json (wake/wake-config.hpp)

// The engine's settings.json, read only (plan ruling P5: the bridge never writes it); {} without a config root.
nlohmann::json engineSettings()
{
	return g_configRoot.empty() ? nlohmann::json::object()
				    : cf::readEngineSettings(engineConfig().userData / L"settings.json");
}

WakeMic wakeMicOf(const cf::MicSourceInfo &source)
{
	WakeMic mic;
	mic.known = true;
	mic.endpointId = cf::wakeEndpointFromSource(source.kind, source.settings);
	mic.deviceName = cf::wakeEndpointName(mic.endpointId);
	if (mic.deviceName.empty()) {
		mic.deviceName = source.name; // Windows does not know the endpoint now: the OBS source's name
	}
	return mic;
}

// wake.json is the installed app's only: a portable copy never writes it (ruling R4 keeps its switch hidden; its mic
// and lead word must not steer the installed app's listener either). Qt thread.
bool wakeFileWanted()
{
	return !portableMode();
}

const char *wakeMicWords(const WakeMic &mic)
{
	if (mic.endpointId == cf::kWakeDefaultEndpoint) {
		return "the Windows default";
	}
	if (mic.endpointId == cf::kWakeCommunicationsEndpoint) {
		return "the Windows default communications device";
	}
	return mic.deviceName.c_str();
}

// wake.json with this mic and the lead word in `settings`. Qt thread. Installed copies only (wakeFileWanted).
void writeWakeFile(const WakeMic &mic, const nlohmann::json &settings)
{
	if (!wakeFileWanted()) {
		return;
	}
	const fs::path file = cf::wakeJsonPath();
	if (file.empty()) {
		blog(LOG_WARNING, "[certifried-bridge] voice open: no local app data folder; wake.json not written");
		return;
	}
	if (!cf::writeWakeJsonAtomic(file,
				     cf::makeWakeJson(cf::wakeLeadWord(settings), mic.endpointId, mic.deviceName))) {
		blog(LOG_WARNING, "[certifried-bridge] voice open: wake.json could not be written");
		return;
	}
	blog(LOG_INFO, "[certifried-bridge] voice open: wake.json written (mic: %s)", wakeMicWords(mic));
}

// The tap attached to the source with this name (mic.start, posted from its worker): that source's endpoint, read
// here on the Qt thread. A source renamed or removed meanwhile is skipped (the tap reports again when it attaches).
void wakeMicAttached(const std::string &sourceName)
{
	if (!wakeFileWanted()) {
		return;
	}
	cf::MicSourceInfo source;
	if (sourceName.empty() || !cf::MicTap::describe(sourceName, source)) {
		return;
	}
	g_wakeMic = wakeMicOf(source);
	writeWakeFile(g_wakeMic, engineSettings());
}

// The voice mic Studio saved (voice.inputDeviceId), resolved as mic.start would: at engine ready, before Studio's
// voice starts, and when the switch is turned on. Qt thread, while OBS's sources exist.
void wakeMicFromSettings()
{
	if (!wakeFileWanted()) {
		return;
	}
	const nlohmann::json settings = engineSettings();
	cf::MicSourceInfo source;
	if (cf::MicTap::describe(cf::wakeVoiceInput(settings), source)) {
		g_wakeMic = wakeMicOf(source);
	} else {
		g_wakeMic = WakeMic{};
		g_wakeMic.known = true;
		g_wakeMic.deviceName = cf::wakeEndpointName(cf::kWakeDefaultEndpoint);
	}
	writeWakeFile(g_wakeMic, settings);
}

// ---------------------------------------------------------------- Task 3.4: Help > Create diagnostics file

// One at a time. The worker reads, scrubs and zips (services/diagnostics.hpp); it checks `cancel` between files and
// is joined at OBS_FRONTEND_EVENT_EXIT (and at unload, if EXIT never came), so it never outlives the module.
struct DiagnosticsJob {
	std::mutex mutex; // guards thread
	std::thread thread;
	std::atomic<bool> cancel{false};
	std::atomic<bool> running{false};
};
DiagnosticsJob g_diag;
QPointer<QAction> g_diagAction;

std::wstring widenUtf8(const char *s)
{
	return s ? QString::fromUtf8(s).toStdWString() : std::wstring();
}

// modules.txt: every loaded module, the OBS version it declares (its obs_module_ver()), and whether the app ships it
// (third-party otherwise, spec 10.4; cf_paths::isBundledModule, the performance guard's rule). UI thread
// (obs_enum_modules).
std::string moduleListText()
{
	struct Ctx {
		std::wstring appDir;
		std::wstring exeDir; // libobs's module paths are relative to it ("../../obs-plugins/64bit/x.dll")
		std::string text;
		int count = 0;
	} ctx;
	ctx.exeDir = fs::path(appExe()).parent_path().wstring();
	ctx.appDir = fs::path(ctx.exeDir).parent_path().parent_path().wstring();
	obs_enum_modules(
		[](void *param, obs_module_t *module) {
			auto *c = static_cast<Ctx *>(param);
			if (!module || c->count >= 1024) {
				return;
			}
			++c->count;
			const char *file = obs_get_module_file_name(module);
			const char *name = obs_get_module_name(module);
			const char *path = obs_get_module_binary_path(module);
			uint32_t ver = 0;
			if (HMODULE lib = static_cast<HMODULE>(obs_get_module_lib(module))) {
				using VerFn = uint32_t (*)(void);
				if (auto fn = reinterpret_cast<VerFn>(GetProcAddress(lib, "obs_module_ver"))) {
					ver = fn();
				}
			}
			const std::string version = ver ? std::to_string((ver >> 24) & 0xFF) + "." +
								    std::to_string((ver >> 16) & 0xFF) + "." +
								    std::to_string(ver & 0xFFFF)
							: std::string("unknown");
			const std::wstring full = path ? cf_paths::absoluteFrom(widenUtf8(path), c->exeDir)
						       : std::wstring();
			const bool third = full.empty() || !cf_paths::isBundledModule(full, c->appDir);
			c->text += std::string(file ? file : "?") + " | " + (name ? name : "") + " | built for OBS " +
				   version + " | " + (third ? "third-party (not shipped with the app)" : "shipped with the app") +
				   " | " + (path ? path : "") + "\r\n";
		},
		&ctx);
	return ctx.text;
}

std::string guardLatestJson()
{
	calldata_t cd;
	calldata_init(&cd);
	std::string out;
	if (proc_handler_call(obs_get_proc_handler(), "performance_guard_latest", &cd)) {
		const char *json = calldata_string(&cd, "json");
		out = json ? json : "";
	}
	calldata_free(&cd);
	return out;
}

bool processElevated()
{
	HANDLE token = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
		return false;
	}
	TOKEN_ELEVATION e{};
	DWORD size = 0;
	const bool elevated = GetTokenInformation(token, TokenElevation, &e, sizeof(e), &size) && e.TokenIsElevated;
	CloseHandle(token);
	return elevated;
}

void joinDiagnostics()
{
	std::lock_guard<std::mutex> lock(g_diag.mutex);
	if (g_diag.thread.joinable()) {
		g_diag.cancel.store(true);
		g_diag.thread.join();
	}
}

void showDiagnosticsResult(const cf::DiagnosticsResult &r)
{
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	auto *box = new QMessageBox(main);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setWindowTitle(QStringLiteral("Diagnostics file"));
	box->setTextInteractionFlags(Qt::TextSelectableByMouse);
	if (r.ok) {
		box->setIcon(QMessageBox::Information);
		box->setText(
			QStringLiteral("The diagnostics file is on your Desktop:\n%1\n\nIt holds your recent logs and "
				       "crash reports with passwords, stream keys, tokens and your privacy words "
				       "removed. Nothing was sent anywhere. Look through it before you share it.")
				.arg(QString::fromStdWString(r.file.filename().wstring())));
		QPushButton *show = box->addButton(QStringLiteral("Show in folder"), QMessageBox::ActionRole);
		box->addButton(QMessageBox::Close);
		const QString folder = QString::fromStdWString(r.file.parent_path().wstring());
		QObject::connect(show, &QPushButton::clicked, box,
				 [folder]() { QDesktopServices::openUrl(QUrl::fromLocalFile(folder)); });
	} else {
		box->setIcon(QMessageBox::Warning);
		box->setText(QString::fromStdString(r.error));
		box->addButton(QMessageBox::Close);
	}
	box->setModal(false);
	box->setWindowModality(Qt::NonModal);
	box->show();
}

// UI thread. toSmokeFolder: the smoke test's request (zip in <config root>\diagnostics-smoke, result to its state).
void createDiagnosticsFile(bool toSmokeFolder)
{
	if (g_configRoot.empty() || g_diag.running.load()) {
		return;
	}
	joinDiagnostics(); // the previous, finished worker
	cf::DiagnosticsInput in;
	in.configRoot = g_configRoot;
	if (toSmokeFolder) {
		in.outDir = g_configRoot / L"diagnostics-smoke";
		std::error_code ec;
		fs::create_directories(in.outDir, ec);
	} else {
		in.outDir = cf::desktopFolder();
	}
	in.appVersion = CF_BRIDGE_VERSION;
	in.allUsersInstall = g_updater && g_updater->allUsersInstall();
	in.elevated = processElevated();
	in.portable = portableMode();
	in.moduleList = moduleListText();
	in.guardJson = guardLatestJson();
	if (g_engine) {
		const std::string token = g_engine->token();
		if (!token.empty()) {
			in.extraSecrets.push_back(token);
		}
	}
	// Final review m5: Veyra's state line and headless.log (info() first: it refreshes the install lookup).
	if (g_veyra) {
		in.veyraState = g_veyra->info();
		in.veyraLog = g_veyra->headlessLog();
		std::string token = g_veyra->tokenForScrub();
		if (!token.empty()) {
			in.extraSecrets.push_back(std::move(token));
		}
	}
	PWSTR profile = nullptr;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, KF_FLAG_DEFAULT, nullptr, &profile)) && profile) {
		in.profileDir = profile;
	}
	CoTaskMemFree(profile);

	g_diag.cancel.store(false);
	g_diag.running.store(true);
	if (g_diagAction) {
		g_diagAction->setEnabled(false);
	}
	blog(LOG_INFO, "[certifried-bridge] diagnostics: making the file");
	auto smoke = toSmokeFolder ? g_smoke : nullptr;
	try {
		std::lock_guard<std::mutex> lock(g_diag.mutex);
		g_diag.thread = std::thread([in = std::move(in), smoke]() mutable {
			cf::DiagnosticsResult r;
			try {
				r = cf::createDiagnostics(in, &g_diag.cancel);
			} catch (...) {
				r.error = "The diagnostics file could not be made (unexpected error).";
			}
			cf::wipeSecrets(in.extraSecrets);
			g_diag.running.store(false);
			onUi([r, smoke]() {
				blog(r.ok ? LOG_INFO : LOG_WARNING, "[certifried-bridge] diagnostics: %s",
				     r.ok ? "file made" : "not made");
				if (g_diagAction) {
					g_diagAction->setEnabled(true);
				}
				if (smoke) {
					nlohmann::json entries = nlohmann::json::array();
					for (const std::string &e : r.entries) {
						entries.push_back({{"name", e}});
					}
					std::lock_guard<std::mutex> lock(smoke->mutex);
					smoke->diagnostics = {{"ok", r.ok},
							      {"file", r.file.u8string()},
							      {"error", r.error},
							      {"entries", entries}};
					return;
				}
				showDiagnosticsResult(r);
			});
		});
	} catch (...) {
		g_diag.running.store(false);
		if (g_diagAction) {
			g_diagAction->setEnabled(true);
		}
		blog(LOG_WARNING, "[certifried-bridge] diagnostics: the worker could not start");
	}
}

// Help > "Create diagnostics file..." (OBS's Help menu, found by its object name so it works in every language);
// Tools > CertiFried Studio when there is no Help menu.
void addDiagnosticsMenu(QMainWindow *main)
{
	QMenu *help = main ? main->findChild<QMenu *>(QStringLiteral("menuBasic_MainMenu_Help")) : nullptr;
	QMenu *menu = help ? help : toolsMenu();
	if (!menu) {
		return;
	}
	if (help) {
		menu->addSeparator();
	}
	g_diagAction = menu->addAction(QStringLiteral("Create diagnostics file..."));
	g_diagAction->setToolTip(QStringLiteral("Makes a zip of recent logs on your Desktop, with passwords, stream "
						"keys and private words removed. Nothing is sent anywhere."));
	QObject::connect(g_diagAction, &QAction::triggered, menu, []() {
		try {
			createDiagnosticsFile(false);
		} catch (...) {
			blog(LOG_WARNING, "[certifried-bridge] diagnostics: failed");
		}
	});
}

// Hands a certifried-studio:// link to Studio (event link {url}: Electron's second-instance), or keeps it for the
// next engine.ready. The link itself is never logged (a pairing link holds a code).
void deliverLink(const std::string &url)
{
	if (g_engine && g_engineStatus.state == cf::EngineState::Ready && g_engine->sendEvent("link", {{"url", url}})) {
		blog(LOG_INFO, "[certifried-bridge] a certifried-studio link was handed to Studio");
		g_pendingLink.clear();
		if (g_smoke) {
			std::lock_guard<std::mutex> lock(g_smoke->mutex);
			g_smoke->linksDelivered++;
		}
		return;
	}
	g_pendingLink = url;
	blog(LOG_INFO, "[certifried-bridge] a certifried-studio link waits for Studio to start");
	if (g_docks) {
		g_docks->showStudio(); // the dock shows "Studio is starting…" meanwhile
	}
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
			g_tray = std::make_unique<cf::TrayItems>(
				[](const std::string &id) {
					if (g_engine) {
						g_engine->sendEvent("tray.click", nlohmann::json{{"id", id}});
					}
				},
				toolsMenu);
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
				const auto offered = std::find_if(
					g_importedDocks.begin(), g_importedDocks.end(), [&](const cf::ServerDock &d) {
						return d.title == t.first && d.url == t.second;
					});
				if (offered == g_importedDocks.end()) {
					continue;
				}
				const std::string hash = cf::dockEntryHash(t.first, t.second);
				if (std::find(pending.begin(), pending.end(), hash) == pending.end()) {
					pending.push_back(hash);
				}
				// Task 2.14: the built-in dock of that kind takes this custom dock's place once it is gone
				cf::rememberInherit(g_docks->memory(), offered->id, offered->title);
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
			const bool wasReady = g_engineStatus.state == cf::EngineState::Ready;
			g_engineStatus = status;
			// The engine that registered the hotkeys and asked the questions is gone: its hotkeys and questions
			// go with it (a restarted engine registers its own again).
			if (wasReady && status.state != cf::EngineState::Ready) {
				// The microphone too: a restarted engine sends mic.start again when it wants it.
				if (g_mic) {
					g_mic->detach();
				}
				// Its sounds too (no events: that engine is gone); the next engine gets a new session.
				if (g_sound) {
					g_sound->engineGone();
				}
				if (g_hotkeys) {
					g_hotkeys->unregisterAll();
				}
				if (g_prompts) {
					g_prompts->closeAll();
				}
			}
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
			if (g_sound) {
				g_sound->engineReady(port, token);
			}
			// After the status callback (the supervisor sets Ready first), so the link goes out now.
			if (!g_pendingLink.empty()) {
				deliverLink(std::string(g_pendingLink));
			}
			// Wake-to-open: the listener's wake.json, with the voice mic and lead word Studio saved.
			try {
				wakeMicFromSettings();
			} catch (...) {
				blog(LOG_WARNING,
				     "[certifried-bridge] voice open: wake.json failed (unexpected error)");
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
	// Task 2.8: the native services.
	g_prompts = std::make_unique<cf::Prompts>();
	g_hotkeys = std::make_unique<cf::GlobalHotkeys>([](const std::string &id) {
		onUi([id]() {
			if (g_engine) {
				g_engine->sendEvent("hotkey.pressed", nlohmann::json{{"id", id}});
			}
		});
	});
	cf::addDialogMethods(g_hostMethods);
	cf::addPromptMethods(g_hostMethods, *g_prompts);
	cf::addClipboardMethods(g_hostMethods);
	cf::addShortcutMethods(g_hostMethods, g_shell);
	cf::addHotkeyMethods(g_hostMethods, *g_hotkeys);
	cf::addLoginItemMethods(g_hostMethods, appExe());
	cf::addLinkMethods(g_hostMethods, appExe());
	// The engine asking the app to quit as a whole. Studio's tray "Quit" is not shown in the app (ruling R9: the app's
	// own Exit quits), so the app says no. An engine that exits 0 on its own is still restarted.
	g_hostMethods.add("app.quit", [](const nlohmann::json &, cf::Reply reply) {
		blog(LOG_INFO, "[certifried-bridge] studio-engine asked the app to quit; not supported yet");
		reply.ok(nlohmann::json{{"ok", false}, {"code", "not_supported"}});
	});

	g_engine = std::make_unique<cf::Supervisor>(std::move(cfg), std::move(cb));

	// Task 2.9: voice commands' microphone. Its callbacks run on the tap's worker, which stopEngine ends before the
	// supervisor goes.
	cf::MicTap::Callbacks mic;
	cf::Supervisor *engine = g_engine.get();
	auto smoke = g_smoke;
	mic.state = [engine, smoke](const std::string &state, const std::string &reason) {
		nlohmann::json data{{"state", state}};
		if (!reason.empty()) {
			data["reason"] = reason;
		}
		engine->sendEvent("mic.state", data);
		if (smoke) {
			std::lock_guard<std::mutex> lock(smoke->mutex);
			smoke->micStates.emplace_back(state, reason);
		}
	};
	mic.pcm = [engine, smoke](float level, const std::int16_t *samples) {
		if (engine->sendPcm(level, samples) && smoke) {
			std::lock_guard<std::mutex> lock(smoke->mutex);
			smoke->micFrames++;
		}
	};
	// Wake-to-open: the source mic.start resolved to (or the Mic/Aux channel-3 source for "communications") goes to
	// wake.json. Only its name crosses threads: its settings are read on the Qt thread (also COM for the device name,
	// and one writer).
	mic.attached = [](const std::string &sourceName) {
		onUi([sourceName]() { wakeMicAttached(sourceName); });
	};
	if (!g_mic) {
		g_mic = cf::MicTap::create(std::move(mic));
	}
	cf::addMicMethods(g_hostMethods, *g_mic);

	// Task 2.10: Studio's sounds. Shut down by stopEngine before the supervisor goes (its events write to it).
	cf::SoundPlayer::Callbacks sound;
	sound.event = [engine, smoke](const std::string &event, const nlohmann::json &data) {
		engine->sendEvent(event, data);
		if (smoke) {
			const auto id = data.find("id");
			const auto reason = data.find("reason");
			std::lock_guard<std::mutex> lock(smoke->mutex);
			smoke->soundEvents.push_back(
				{event, id != data.end() && id->is_string() ? id->get<std::string>() : "",
				 reason != data.end() && reason->is_string() ? reason->get<std::string>() : ""});
		}
	};
	sound.log = [](const std::string &line) {
		blog(LOG_INFO, "[certifried-bridge] sound: %s", line.c_str());
	};
	if (!g_sound) {
		g_sound = new cf::SoundPlayer(std::move(sound));
	}
	cf::addSoundMethods(g_hostMethods, *g_sound);

	g_engine->start();
}

// host.quit, up to 5 s for the engine to exit, then its job is closed. Blocks the Qt thread for that long at most.
void stopEngine(std::chrono::milliseconds grace)
{
	g_uiAlive->store(false);
	if (g_linkPipe) {
		g_linkPipe->stop();
	}
	// Before the supervisor: the tap's callbacks write to it. Also takes the tap off its OBS source.
	if (g_mic) {
		g_mic->shutdown();
	}
	if (g_sound) {
		g_sound->shutdown();
	}
	if (g_engine) {
		g_engine->stop(grace);
		g_engine.reset();
	}
	cf::stopShellWorker(g_shell);
	g_shell.reset();
	if (g_hotkeys) {
		g_hotkeys->stop();
	}
}

// FINISHED_LOADING, when studio-engine runs: the link registration (link-pipe.hpp), and a link the app was started with
// ("<exe>" --cf-link <url>; rule D03 lets only exactly that shape keep its link), for the first engine.ready.
void linksAtStart()
{
	try {
		cf::registerLinksAtStart(appExe(), portableMode());
	} catch (...) {
		blog(LOG_WARNING, "[certifried-bridge] certifried-studio links: the registration check failed");
	}
	// From the process's own command line: rule D03 took the link out of argv, so Qt's arguments() (and OBS's restart
	// list) never hold it.
	std::vector<std::string> args;
	int wargc = 0;
	if (LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wargc)) {
		for (int i = 0; i < wargc; ++i) {
			args.push_back(cf::toUtf8(wargv[i]));
		}
		LocalFree(wargv);
	}
	const std::string link = cf::argvLink(args);
	if (!link.empty()) {
		deliverLink(link);
	}
}

void onFrontendEvent(enum obs_frontend_event event, void *)
{
	// Before the output runs: whatever rests is awake again for its first frame.
	if (g_appUse && cf::isOutputStartingEvent(event)) {
		g_appUse->starting();
	}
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
		if (g_engine) {
			linksAtStart();
		}
		// Task 4.1: the summary of the first run's import, once.
		cf::firstrun::onFinishedLoading();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		// Task 3.4: a diagnostics file still being made stops at its next file.
		joinDiagnostics();
		g_appUse.reset();
		// After OBS saved its custom browser docks (saveAll): the CertiFried ones Studio took are taken out.
		removeTakenDocks(true);
		// Task 2.14: saveAll also put the dock layout (DockState) in user.ini's settings, holding the places the server
		// docks took this session. user.ini is written first, then docks.json says those places are settled: after a
		// crash before this point, the next start takes them again.
		if (g_docks && g_docks->hasUnsavedPlaces()) {
			if (config_t *cfg = obs_frontend_get_user_config()) {
				config_save_safe(cfg, "tmp", nullptr);
			}
			g_docks->savePlaces();
		}
		// The docks' browsers close while CEF still runs; the tray submenu goes with the menus.
		if (g_tray) {
			g_tray->close();
			g_tray.reset();
		}
		if (g_docks) {
			g_docks->close();
			g_docks.reset();
		}
		// Questions still open answer null; their windows go while Qt still runs.
		if (g_prompts) {
			g_prompts->closeAll();
		}
		// Task 5.4: headless Veyra ends before the updater too (it replaces <app>\veyra-headless). At most ~3.5 s, and
		// only when it runs.
		stopVeyraHost();
		// Before the updater: an update started at exit replaces studio-engine's files.
		stopEngine(cf::Supervisor::kQuitGrace);
		g_prompts.reset();
		// Wake-to-open: wake.json once more, with the lead word as Studio left it. OBS's sources are gone by now
		// (ClearSceneData runs before EXIT), so the mic is the one last written.
		if (g_wakeMic.known && wakeFileWanted()) {
			try {
				writeWakeFile(g_wakeMic, engineSettings());
			} catch (...) {
				blog(LOG_WARNING, "[certifried-bridge] voice open: wake.json failed at the close");
			}
		}
		// Task 4.1: the first-run wizard's plan (OBS Studio's settings, the profile changes), now that OBS and the
		// bridge have saved everything they write at a close (saveAll, the dock places above); OBS's own restart
		// (rule F01) follows. The callbacks run newest first, so the bridge's comes after every other plugin's.
		cf::firstrun::onExit();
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

// The shared Tools -> "CertiFried Studio" submenu, made on first use; nullptr when the frontend gives no Tools entry.
QMenu *toolsMenu()
{
	if (!g_toolsMenu) {
		auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
		auto *tools = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction("CertiFried Studio"));
		if (!tools) {
			return nullptr;
		}
		g_toolsMenu = new QMenu(QStringLiteral("CertiFried Studio"), main);
		tools->setMenu(g_toolsMenu);
	}
	return g_toolsMenu;
}

// Task 2.11: Tools > CertiFried Studio > "Allow other devices to control the app (websocket)". It sets "cf_allow_lan"
// in obs-websocket's config.json; rule W01 reads it when the server starts, so it takes effect after a restart.
void addWebsocketMenu(const fs::path &wsFile, bool allowLan)
{
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	QMenu *menu = toolsMenu();
	if (!menu) {
		return;
	}
	QAction *lan = menu->addAction(QStringLiteral("Allow other devices to control the app (websocket)"));
	lan->setCheckable(true);
	lan->setChecked(allowLan);
	QObject::connect(lan, &QAction::toggled, lan, [lan, wsFile, main](bool on) {
		try {
			const cf::WsEnsureResult r = cf::setWebsocketAllowLan(wsFile, on);
			if (!r.ok) {
				const QSignalBlocker block(lan);
				lan->setChecked(!on);
				blog(LOG_WARNING, "[certifried-bridge] websocket: the switch was not saved: %s",
				     r.message.c_str());
				QMessageBox::warning(main, QStringLiteral("CertiFried Studio"),
						     QString::fromStdString(r.message));
				return;
			}
			blog(LOG_INFO, "[certifried-bridge] websocket: other devices %s from the next start",
			     on ? "allowed" : "not allowed");
			QMessageBox::information(
				main, QStringLiteral("CertiFried Studio"),
				QStringLiteral("This takes effect after you restart CertiFried Studio."));
		} catch (...) {
			blog(LOG_WARNING, "[certifried-bridge] websocket: the switch failed (unexpected error)");
		}
	});
}

// Wake-to-open: Tools > CertiFried Studio > "Open the Studio by voice when it's closed" (wake/wake-switch.hpp). The
// switch is the Run value (plan ruling P3), off by default; read again each time the menu opens, since the listener's
// tray "Turn off" removes the same value. Installed copies only (controller ruling): a portable copy never shows the
// item, so it never writes the Run value (an entry that starts at sign-in belongs to the installed app).
void addWakeMenu()
{
	if (portableMode()) {
		blog(LOG_INFO,
		     "[certifried-bridge] voice open: a portable copy; the switch is offered by the installed app only");
		return;
	}
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	QMenu *menu = toolsMenu();
	if (!menu) {
		return;
	}
	QAction *wake = menu->addAction(QString::fromUtf8(cf::kWakeMenuText));
	wake->setCheckable(true);
	wake->setChecked(cf::wakeSwitchOn());
	QObject::connect(menu, &QMenu::aboutToShow, wake, [wake]() {
		try {
			const QSignalBlocker block(wake);
			wake->setChecked(cf::wakeSwitchOn());
		} catch (...) {
		}
	});
	const fs::path appDir = fs::path(appExe()).parent_path().parent_path().parent_path();
	QObject::connect(wake, &QAction::toggled, wake, [wake, main, appDir](bool on) {
		try {
			if (on) {
				// The listener reads wake.json as it starts: written first, with the voice mic Studio saved.
				try {
					wakeMicFromSettings();
				} catch (...) {
					blog(LOG_WARNING,
					     "[certifried-bridge] voice open: wake.json failed (unexpected error)");
				}
			}
			bool ok = false;
			bool startsAtSignInOnly = false;
			try {
				ok = cf::setWakeSwitch(on, appDir, &startsAtSignInOnly);
			} catch (...) {
				blog(LOG_WARNING,
				     "[certifried-bridge] voice open: the switch failed (unexpected error)");
			}
			if (ok) {
				if (on && startsAtSignInOnly) {
					QMessageBox::information(
						main, QStringLiteral("CertiFried Studio"),
						QStringLiteral(
							"The listener starts at your next sign-in (CertiFried Studio "
							"is running as administrator)."));
				}
				return;
			}
			const QSignalBlocker block(wake);
			wake->setChecked(cf::wakeSwitchOn());
			QMessageBox::warning(
				main, QStringLiteral("CertiFried Studio"),
				on ? QStringLiteral(
					     "Windows did not let the app add the voice listener to the programs that "
					     "start when you sign in, so it stays off.")
				   : QStringLiteral(
					     "Windows did not let the app remove the voice listener from the programs "
					     "that start when you sign in, so it stays on."));
		} catch (...) {
			blog(LOG_WARNING, "[certifried-bridge] voice open: the switch failed (unexpected error)");
		}
	});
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

// Task 5.4: the Veyra sources' procs (plugins/veyra-source). Any thread; they never wait on the child. No input:
// security ruling, a source (scene data, shared and imported) never names the folder Veyra's DLLs load from.
//   void certifried_veyra_ensure(out string json): a source wants Veyra now (starts it if needed); json is
//     veyra-rules.hpp hostJson, with port, session and token once it is ready. Never log it.
//   void certifried_veyra_info(out string json): the same without wanting Veyra, port or token.
void procVeyraEnsure(void *, calldata_t *cd)
{
	try {
		const std::string json = g_veyra ? g_veyra->ensure() : std::string(R"({"state":"off"})");
		calldata_set_string(cd, "json", json.c_str());
	} catch (...) {
		calldata_set_string(cd, "json", R"({"state":"failed","text":"Veyra could not be started."})");
	}
}

void procVeyraInfo(void *, calldata_t *cd)
{
	try {
		const std::string json = g_veyra ? g_veyra->info() : std::string(R"({"state":"off"})");
		calldata_set_string(cd, "json", json.c_str());
	} catch (...) {
		calldata_set_string(cd, "json", R"({"state":"failed"})");
	}
}

// void certifried_app_use(out bool going_out, out bool on_screen): services/app-use.hpp. Any thread.
void procAppUse(void *, calldata_t *cd)
{
	calldata_set_bool(cd, "going_out", g_pictureGoesOut.load());
	calldata_set_bool(cd, "on_screen", g_pictureOnScreen.load());
}

void startAppUse()
{
	proc_handler_add(obs_get_proc_handler(), "void certifried_app_use(out bool going_out, out bool on_screen)",
			 procAppUse, nullptr);
	signal_handler_add(obs_get_signal_handler(), "void certifried_app_use_changed()");
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	g_appUse = std::make_unique<cf::AppUse>(
		main, []() { return outputsBusyNow() || cf::OutputWatch::anyActive(); },
		[](const cf::AppUse::State &s) {
			g_pictureGoesOut = s.goingOut;
			g_pictureOnScreen = s.onScreen;
			if (g_veyra) {
				g_veyra->setAppUsed(s.goingOut || s.onScreen);
			}
			calldata_t cd;
			calldata_init(&cd);
			signal_handler_signal(obs_get_signal_handler(), "certifried_app_use_changed", &cd);
			calldata_free(&cd);
		});
}

// Folders where a Veyra "install" may never be loaded from (a runtime root there is refused): the temp folders,
// Downloads, and this app's scene-collection folder.
std::vector<fs::path> veyraRefusedDirs()
{
	std::vector<fs::path> dirs;
	wchar_t buf[MAX_PATH * 2]{};
	if (DWORD n = GetTempPathW(static_cast<DWORD>(std::size(buf)), buf); n && n < std::size(buf)) {
		dirs.emplace_back(std::wstring(buf, n));
		wchar_t longBuf[MAX_PATH * 2]{};
		if (DWORD m = GetLongPathNameW(buf, longBuf, static_cast<DWORD>(std::size(longBuf))); m && m < std::size(longBuf)) {
			dirs.emplace_back(std::wstring(longBuf, m));
		}
	}
	for (const wchar_t *var : {L"TEMP", L"TMP"}) {
		if (DWORD n = GetEnvironmentVariableW(var, buf, static_cast<DWORD>(std::size(buf))); n && n < std::size(buf)) {
			dirs.emplace_back(std::wstring(buf, n));
		}
	}
	if (DWORD n = GetWindowsDirectoryW(buf, static_cast<UINT>(std::size(buf))); n && n < std::size(buf)) {
		dirs.push_back(fs::path(std::wstring(buf, n)) / L"Temp");
	}
	const auto known = [](const KNOWNFOLDERID &id) {
		PWSTR p = nullptr;
		fs::path out;
		if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p)) && p) {
			out = fs::path(p);
		}
		CoTaskMemFree(p);
		return out;
	};
	if (const fs::path downloads = known(FOLDERID_Downloads); !downloads.empty()) {
		dirs.push_back(downloads);
	}
	if (const fs::path local = known(FOLDERID_LocalAppData); !local.empty()) {
		dirs.push_back(local / L"Temp");
	}
	if (!g_configRoot.empty()) {
		dirs.push_back(g_configRoot / L"basic" / L"scenes");
	}
	return dirs;
}

// Tools > CertiFried Studio > "Veyra folder...": the only way to name the Veyra install by hand (the app's own
// folder picker; kept in the bridge's config). Qt thread.
void chooseVeyraFolder()
{
	if (!g_veyra) {
		return;
	}
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	const fs::path current = g_veyra->overrideFolder();
	QMessageBox ask(QMessageBox::Question, QStringLiteral("Veyra folder"),
			current.empty()
				? QStringLiteral("CertiFried Studio finds your Veyra install by itself. Choose its folder only "
						 "if it is not found (for example a portable copy).")
				: QStringLiteral("Veyra is used from the folder you chose:\n%1")
					  .arg(QString::fromStdWString(current.wstring())),
			QMessageBox::Cancel, main);
	QPushButton *pick = ask.addButton(QStringLiteral("Choose folder…"), QMessageBox::AcceptRole);
	QPushButton *forget = current.empty() ? nullptr
					      : ask.addButton(QStringLiteral("Find it by itself"), QMessageBox::ResetRole);
	ask.exec();
	if (forget && ask.clickedButton() == forget) {
		g_veyra->clearOverride();
		return;
	}
	if (ask.clickedButton() != pick) {
		return;
	}
	const QString dir = QFileDialog::getExistingDirectory(main, QStringLiteral("Choose the folder Veyra is installed in"));
	if (dir.isEmpty()) {
		return;
	}
	std::string why;
	if (!g_veyra->setOverrideFolder(fs::path(QDir::toNativeSeparators(dir).toStdWString()), why)) {
		QMessageBox::warning(main, QStringLiteral("Veyra folder"), QString::fromStdString(why));
	}
}

void startVeyraHost()
{
	cf::veyra::HostConfig cfg;
	cfg.appDir = fs::path(appExe()).parent_path().parent_path().parent_path();
	cfg.exe = cfg.appDir / L"veyra-headless" / L"veyra-headless.exe";
	if (!g_pluginDir.empty()) {
		cfg.memoryFile = g_pluginDir / L"veyra-install.txt";
		cfg.overrideFile = g_pluginDir / L"veyra-folder.txt";
	}
	cfg.refusedDirs = veyraRefusedDirs();
	cfg.parentPid = GetCurrentProcessId();
	cf::veyra::HostCallbacks cb;
	cb.log = [](const std::string &line) {
		blog(LOG_INFO, "[certifried-bridge] %s", line.c_str());
	};
	cb.notice = [](const std::string &text) {
		const QString t = QString::fromStdString(text);
		onUi([t]() { showNotice(QStringLiteral("CertiFried Studio"), t); });
	};
	g_veyra = new cf::veyra::VeyraHost(std::move(cfg), std::move(cb));
	proc_handler_add(obs_get_proc_handler(), "void certifried_veyra_ensure(out string json)", procVeyraEnsure,
			 nullptr);
	proc_handler_add(obs_get_proc_handler(), "void certifried_veyra_info(out string json)", procVeyraInfo, nullptr);
	if (!g_pluginDir.empty()) {
		if (QMenu *menu = toolsMenu()) {
			QAction *veyra = menu->addAction(QStringLiteral("Veyra folder…"));
			QObject::connect(veyra, &QAction::triggered, veyra, []() {
				try {
					chooseVeyraFolder();
				} catch (...) {
					blog(LOG_WARNING, "[certifried-bridge] the Veyra folder could not be chosen");
				}
			});
		}
	}
}

void stopVeyraHost()
{
	if (g_veyra) {
		g_veyra->stop();
	}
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

	// Task 5.4: before any scene is loaded (a Veyra source may ask for Veyra as its scene loads). Nothing starts until
	// a source asks.
	startVeyraHost();
	startAppUse();

	// Task 4.1: the first-run wizard's proc (rule F01 calls it in OBSInit), and what the last run left for this start
	// (OBS Studio's browser dock profile, before OBS starts the browser).
	{
		cf::firstrun::Context fr;
		fr.configRoot = g_configRoot;
		fr.appDir = fs::path(appExe()).parent_path().parent_path().parent_path();
		fr.portable = !g_configRoot.empty() && portableMode();
		if (!g_configRoot.empty() && cf::Supervisor::filesPresent(engineConfig())) {
			// The wizard asks on the Qt UI thread, where g_engine lives.
			fr.engineRequest = [](const std::string &method, const nlohmann::json &params,
					      std::function<void(bool, const nlohmann::json &)> done) {
				return g_engine && g_engine->request(method, params, std::move(done));
			};
		}
		// Fix round 1: the copy replaced user.ini and its dock layout, which has none of the CertiFried docks. At this
		// close the docks are already gone (EXIT closed them before the plan runs): their memory forgets the places, so
		// the next start places them as on a first start.
		fr.settingsCopied = []() {
			if (g_pluginDir.empty()) {
				return;
			}
			const fs::path file = g_pluginDir / L"docks.json";
			const auto text = cf::firstrun::readFileCapped(file, 64 * 1024);
			if (!text) {
				return;
			}
			cf::DockMemory memory = cf::parseDockMemory(*text);
			cf::forgetDockPlaces(memory);
			if (!cf::writeFileAtomically(file, cf::dockMemoryText(memory))) {
				blog(LOG_WARNING, "[certifried-bridge] first run: docks.json could not be saved");
			} else {
				blog(LOG_INFO, "[certifried-bridge] first run: the CertiFried docks are placed again at the next start");
			}
		};
		// Task 4.4a, CI's accept-all wizard run only: browser docks whose making is still queued when the restart
		// closes the app (wizard.cpp, smokeCloseWhileQueued).
		fr.smokeDocks = [](const std::string &url, std::uint32_t busyMs,
				   std::function<void(bool busy, int docks, bool tabbed)> then) {
			return g_docks && g_docks->openSmokeDocks(url, busyMs, std::move(then));
		};
		cf::firstrun::onModuleLoad(std::move(fr));
		if (!g_configRoot.empty()) {
			if (QMenu *menu = toolsMenu()) {
				QAction *again = menu->addAction(
					QString::fromStdString(cf::firstrun::wizardMenuItem(false).text));
				// Final review m4: never while live or recording (the wizard's Finish changes settings and
				// restarts the app); the item says why when it is off.
				QObject::connect(menu, &QMenu::aboutToShow, again, [again]() {
					try {
						const auto item = cf::firstrun::wizardMenuItem(outputsBusyNow());
						again->setEnabled(item.enabled);
						again->setText(QString::fromStdString(item.text));
					} catch (...) {
					}
				});
				QObject::connect(again, &QAction::triggered, again, []() {
					if (outputsBusyNow()) {
						blog(LOG_INFO, "[certifried-bridge] first run: not opened again while an output runs");
						return;
					}
					cf::firstrun::openFromMenu();
				});
			}
		}
	}

	// Task 2.11: obs-websocket's config.json gets the server on, auth on and a password (the person's own port and
	// password are kept). obs-websocket, a core module, has already read it; rule W02 makes it read it again at its
	// obs_module_post_load, right before the server starts. Never logs the password.
	{
		const fs::path wsFile = (g_configRoot.empty() ? configRoot : g_configRoot) / L"plugin_config" /
					L"obs-websocket" / L"config.json";
		const cf::WsEnsureResult ws = cf::ensureWebsocketConfigFile(wsFile);
		blog(ws.ok ? LOG_INFO : LOG_WARNING, "[certifried-bridge] websocket: %s", ws.message.c_str());
		if (ws.forcedServer || ws.forcedAuth) {
			blog(LOG_INFO, "[certifried-bridge] websocket: %s%s%s back on (Studio connects through it)",
			     ws.forcedServer ? "the server" : "", ws.forcedServer && ws.forcedAuth ? " and " : "",
			     ws.forcedAuth ? "the password check" : "");
		}
		addWebsocketMenu(wsFile, ws.allowLan);
	}
	// Wake-to-open: "Open the Studio by voice when it's closed", next to the websocket switch.
	addWakeMenu();

	// Rule M01 made Local\CertiFriedStudio-App before anything loaded; Electron Studio 0.2.32 refuses to start only
	// while it can open it (OpenMutexW SYNCHRONIZE). If it is missing, say so: Electron Studio would not see this app.
	if (HANDLE app = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\CertiFriedStudio-App")) {
		CloseHandle(app);
	} else {
		blog(LOG_WARNING,
		     "[certifried-bridge] Local\\CertiFriedStudio-App cannot be opened (%lu): Electron Studio would not see "
		     "that this app runs",
		     GetLastError());
	}

	// certifried-studio:// links from a second copy (rules D01-D03), as early as possible: that copy waits at most 5 s.
	if (!g_configRoot.empty() && cf::Supervisor::filesPresent(engineConfig())) {
		g_linkPipe = std::make_unique<cf::LinkPipe>(
			[](const std::string &url) { onUi([url]() { deliverLink(url); }); });
		const std::wstring pipeName = cf::currentLinkPipeName();
		if (pipeName.empty() || !g_linkPipe->start(pipeName)) {
			g_linkPipe.reset();
		}
	}

	const auto current = cf::parseVersion(CF_BRIDGE_VERSION);
	if (!current) {
		blog(LOG_WARNING, "[certifried-bridge] version '%s' is not <x.y.z>-cf.<n>; updater off",
		     CF_BRIDGE_VERSION);
		return true;
	}

	// Final review I3: a portable copy checks and says so, but never runs Setup (which would install another copy).
	g_updater = new cf::Updater(pluginDir, configRoot, *current, portableMode());
	QObject::connect(g_updater, &cf::Updater::portableUpdateAvailable, g_updater,
			 [](const QString &text) {
				 try {
					 showStartupNotice(text);
				 } catch (...) {
					 blog(LOG_WARNING, "[certifried-bridge] the portable update notice failed");
				 }
			 });
	obs_frontend_add_tools_menu_item("CertiFried updates…", openUpdatesDialog, nullptr);
	// Fix round 1 (Task 3.4 review I1), for the performance guard's "Restart elevated", Qt UI thread only (another thread
	// gets queued=true and no hand-off; after EXIT, when the updater is gone, nothing is queued):
	//   certifried_install_queued(out bool queued): an update or rollback would start at this close;
	//   certifried_restart_handoff(): this close hands over to a new elevated copy, so no installer starts at it.
	// The guard calls them only while the app runs (its dock, before EXIT), never after this module unloads.
	proc_handler_add(
		obs_get_proc_handler(), "void certifried_install_queued(out bool queued)",
		[](void *, calldata_t *cd) {
			const bool ui = qApp && QThread::currentThread() == qApp->thread();
			calldata_set_bool(cd, "queued", !ui || (g_updater && g_updater->installQueued()));
		},
		nullptr);
	proc_handler_add(
		obs_get_proc_handler(), "void certifried_restart_handoff()",
		[](void *, calldata_t *) {
			if (qApp && QThread::currentThread() == qApp->thread() && g_updater) {
				g_updater->setRestartHandoff();
				blog(LOG_INFO,
				     "[certifried-bridge] Restart elevated: no installer starts at this exit");
			}
		},
		nullptr);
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
	// Task 3.4: Help > Create diagnostics file.
	addDiagnosticsMenu(static_cast<QMainWindow *>(obs_frontend_get_main_window()));
	if (g_smoke) {
		cf::SmokeActions actions;
		actions.runProbe = [](bool startHelper) {
			onUi([startHelper]() {
				if (g_docks) {
					g_docks->runSmokeProbe(startHelper);
				}
			});
		};
		// Through the same handler the engine's docks.set reaches (a fixed list; the engine sends its own at start).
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
		// Task 2.8: shell.readShortcut through the same handler the engine's request reaches; the reply message is
		// kept for read-shortcut-result.
		actions.readShortcut = [](const std::string &path) {
			auto smoke = g_smoke;
			onUi([path, smoke]() {
				cf::Reply reply(nlohmann::json("smoke"), [smoke](const nlohmann::json &message) {
					std::lock_guard<std::mutex> lock(smoke->mutex);
					smoke->shortcut = message;
				});
				g_hostMethods.dispatch("shell.readShortcut", nlohmann::json{{"path", path}}, reply);
			});
		};
		// Task 2.9: mic.start / mic.stop through the same handlers the engine's requests reach.
		actions.micStart = [](const std::string &deviceId) {
			onUi([deviceId]() {
				g_hostMethods.dispatch("mic.start", nlohmann::json{{"deviceId", deviceId}},
						       cf::Reply());
			});
		};
		actions.micStop = []() {
			onUi([]() { g_hostMethods.dispatch("mic.stop", nlohmann::json::object(), cf::Reply()); });
		};
		// Task 2.10: sound.play of one of the engine's own sounds, through the same handler the engine's request
		// reaches, silent (volume 0) on the default device.
		actions.soundPlay = [](const std::string &name, const std::string &id) {
			onUi([name, id]() {
				const std::string src = "http://127.0.0.1:" + std::to_string(g_engineStatus.httpPort) +
							"/sounds/" + name;
				g_hostMethods.dispatch(
					"sound.play",
					nlohmann::json{{"id", id}, {"src", src}, {"volume", 0}, {"sinkId", "default"}},
					cf::Reply());
			});
		};
		actions.soundsDecoded = []() {
			return g_sound ? g_sound->decodedSounds() : 0;
		};
		// Task 2.10b (B.6): whether a process is in the engine's job, and a program started through the same
		// shell.launch handler Studio's own launches reach (Windows' PING.EXE on the loopback, hidden).
		actions.jobHolds = [](std::uint32_t pid) {
			auto smoke = g_smoke;
			onUi([pid, smoke]() {
				const int in = g_engine ? g_engine->jobHolds(pid) : -1;
				std::lock_guard<std::mutex> lock(smoke->mutex);
				smoke->job = nlohmann::json{{"pid", pid}, {"inJob", in}};
			});
		};
		actions.launch = []() {
			auto smoke = g_smoke;
			onUi([smoke]() {
				wchar_t sys[MAX_PATH];
				const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
				const std::string ping =
					n > 0 && n < MAX_PATH
						? QString::fromWCharArray(sys, (int)n).toStdString() + "\\PING.EXE"
						: std::string();
				cf::Reply reply(nlohmann::json("smoke"), [smoke](const nlohmann::json &message) {
					std::lock_guard<std::mutex> lock(smoke->mutex);
					smoke->launch = message;
				});
				g_hostMethods.dispatch(
					"shell.launch",
					nlohmann::json{{"file", ping},
						       {"args", nlohmann::json::array({"-n", "600", "127.0.0.1"})},
						       {"hidden", true}},
					reply);
			});
		};
		// Task 3.4: the diagnostics file into <config root>\diagnostics-smoke.
		actions.diagnostics = []() {
			onUi([]() { createDiagnosticsFile(true); });
		};
		cf::registerSmokeVendor(g_smoke, std::move(actions));
	}
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
	// Normally joined at OBS_FRONTEND_EVENT_EXIT; the worker never outlives the module.
	joinDiagnostics();
	// Normally gone at OBS_FRONTEND_EVENT_EXIT. If that never came, Qt may already be gone: never delete them now.
	(void)g_docks.release();
	(void)g_tray.release();
	(void)g_prompts.release();
	// Normally already stopped at OBS_FRONTEND_EVENT_EXIT. If that never came, close the job now.
	stopEngine(std::chrono::milliseconds(0));
	stopVeyraHost();
	// The Updater is deleted on OBS_FRONTEND_EVENT_EXIT while Qt is still running. If that event
	// never came, it is left alone: deleting Qt objects after the application is gone is unsafe.
}
