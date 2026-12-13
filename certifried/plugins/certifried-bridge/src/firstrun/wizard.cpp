// The first-run wizard (Task 4.1): the proc cf_first_run (rule F01), the wizard itself and Finish, and what happens at
// the app's close and at the next start. See wizard.hpp for the whole flow.

#include "firstrun/wizard.hpp"

#include "docks/browser-settle.hpp"
#include "firstrun/import-files.hpp"
#include "firstrun/pages.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QApplication>
#include <QHostAddress>
#include <QMainWindow>
#include <QMessageBox>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QWizard>

#include <shlobj.h>

#include <ctime>
#include <memory>

namespace cf::firstrun {

namespace fs = std::filesystem;

namespace {

Context g_ctx;
QPointer<QWizard> g_wizard;
// A plan saved by Finish in this session: only such a plan is applied at this session's close (fix round 1, I1). A plan
// found at the start was left by a session that never closed and is dropped (dropUnfinishedPlan).
bool g_planThisSession = false;
bool g_openedThisSession = false;

bool acceptAllMode()
{
	char buf[32];
	const DWORD n = GetEnvironmentVariableA("CF_SMOKE_WIZARD", buf, sizeof(buf));
	return n > 0 && n < sizeof(buf) && std::string(buf, n) == "accept-all";
}

fs::path stockSettingsDir()
{
	PWSTR raw = nullptr;
	fs::path out;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, nullptr, &raw)) && raw) {
		out = fs::path(raw) / L"obs-studio";
	}
	CoTaskMemFree(raw);
	return out;
}

void logLines(const std::vector<std::string> &lines)
{
	for (const std::string &l : lines) {
		blog(LOG_INFO, "[certifried-bridge] first run: %s", l.c_str());
	}
}

QString joined(const std::vector<std::string> &lines)
{
	QString text;
	for (const std::string &l : lines) {
		if (!text.isEmpty()) {
			text += QStringLiteral("\n\n");
		}
		text += QString::fromStdString(l);
	}
	return text;
}

// Non-modal, so nothing waits on it (CI's accept-all run included).
void showBox(QMessageBox::Icon icon, const QString &text)
{
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	auto *box = new QMessageBox(icon, QStringLiteral("CertiFried Studio"), text, QMessageBox::Ok, main);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setTextInteractionFlags(Qt::TextSelectableByMouse);
	box->setModal(false);
	box->setWindowModality(Qt::NonModal);
	box->show();
}

// Task 4.4a: how long the restart waits for CEF's thread to run every queued making of a browser (then it restarts
// anyway; the bridge's own docks wait again at the close).
constexpr std::chrono::milliseconds kRestartSettle{10000};

// OBS's own restart (rule F02, registered at every start, so also after Setup's copy). Refused while an output runs:
// the plan then waits for this session's close.
void restartNow()
{
	calldata_t cd;
	calldata_init(&cd);
	const bool found = proc_handler_call(obs_get_proc_handler(), "certifried_restart_app", &cd);
	const bool restarting = found && calldata_bool(&cd, "done");
	calldata_free(&cd);
	if (!restarting) {
		blog(LOG_INFO, "[certifried-bridge] first run: no restart now (%s); the plan is applied when the app closes",
		     found ? "an output is active" : "this build has no restart proc");
		showBox(QMessageBox::Information,
			QStringLiteral("CertiFried Studio brings in your settings when it closes. Close it and open it "
				       "again when you are ready (not while you are live or recording)."));
	}
}

// CI's accept-all run only (Task 4.4a): a local page on 127.0.0.1 that never answers. It keeps at most 16 connections
// and drops whatever they send (never read as anything), so the test dock is still loading when the app closes.
class NeverAnswers : public QTcpServer {
public:
	explicit NeverAnswers(QObject *parent) : QTcpServer(parent)
	{
		setMaxPendingConnections(16);
		connect(this, &QTcpServer::newConnection, this, [this]() {
			while (QTcpSocket *socket = nextPendingConnection()) {
				if (connections_ >= 16) {
					socket->abort();
					socket->deleteLater();
					continue;
				}
				if (connections_++ == 0) {
					blog(LOG_INFO, "[certifried-bridge] first run: test: the page that never answers got a "
						       "request");
				}
				connect(socket, &QTcpSocket::readyRead, socket, [socket]() { socket->readAll(); });
			}
		});
	}
	int connections() const { return connections_; }

private:
	int connections_ = 0;
};

// CEF's thread busy, as when it makes several dock browsers at once; and how long the test dock's request may take to
// reach the page before the restart (CI's runner is slow).
constexpr std::uint32_t kSmokeBusyMs = 1500;
constexpr int kSmokeRequestWaitMs = 15000;

// CI's accept-all run only: right before the restart, CEF's thread is kept busy and a test dock opens on the page that
// never answers, so the restart closes the app while that dock's browser is still being made and then loading (the
// owner's crash, Task 4.4). `then(server)` follows on the Qt thread (server null when the page could not listen).
void smokeCloseWhileLoading(std::function<void(QPointer<NeverAnswers>)> then)
{
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	QPointer<NeverAnswers> server = new NeverAnswers(main);
	if (!server->listen(QHostAddress::LocalHost, 0)) {
		blog(LOG_WARNING, "[certifried-bridge] first run: test: the local page could not listen");
		delete server.data();
		then(nullptr);
		return;
	}
	const std::string url = "http://127.0.0.1:" + std::to_string(server->serverPort()) + "/never-answers";
	auto opened = [server, then](bool busy, bool dock) {
		blog(LOG_INFO,
		     "[certifried-bridge] first run: test: a browser dock opened on a page that never answers while CEF's "
		     "thread was busy (busy %s, dock %s)",
		     busy ? "yes" : "no", dock ? "yes" : "no");
		then(server);
	};
	if (!g_ctx.smokeDock || !g_ctx.smokeDock(url, kSmokeBusyMs, opened)) {
		opened(false, false);
	}
}

// The restart closes the main window, and with it every browser dock. Task 4.4a: a browser dock deleted while
// obs-browser's task that makes its browser still waits on CEF's thread crashes the app (docks/browser-settle.hpp), so
// the restart waits for a barrier behind those tasks first (at most kRestartSettle).
void requestRestart(QPointer<NeverAnswers> smoke)
{
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	settleBrowsersThen(main, kRestartSettle, [smoke](SettleResult result, int rounds) {
		blog(result == SettleResult::TimedOut ? LOG_WARNING : LOG_INFO,
		     "[certifried-bridge] first run: browser docks before the restart: %s (%d round(s))",
		     settleResultName(result), rounds);
		if (!smoke) {
			restartNow();
			return;
		}
		// The test: its dock's request reaches the page first, so the app closes while that page loads.
		auto *wait = new QTimer(smoke);
		wait->setInterval(100);
		auto waited = std::make_shared<int>(0);
		QObject::connect(wait, &QTimer::timeout, wait, [smoke, wait, waited]() {
			*waited += 100;
			if (smoke && smoke->connections() == 0 && *waited < kSmokeRequestWaitMs) {
				return;
			}
			wait->stop();
			blog(LOG_INFO, "[certifried-bridge] first run: test: restarting while the test dock loads (request %s)",
			     smoke && smoke->connections() > 0 ? "seen" : "not seen");
			wait->deleteLater();
			try {
				restartNow();
			} catch (...) {
				blog(LOG_WARNING, "[certifried-bridge] first run: the restart could not be asked for");
			}
		});
		wait->start();
	});
}

std::tm localNow()
{
	const std::time_t t = std::time(nullptr);
	std::tm local{};
	localtime_s(&local, &t);
	return local;
}

class Wizard : public QWizard {
public:
	Wizard(std::shared_ptr<WizardState> state, QWidget *parent) : QWizard(parent), state_(std::move(state))
	{
		setWindowTitle(QStringLiteral("Welcome to CertiFried Studio"));
		setOption(QWizard::NoBackButtonOnStartPage, true);
		setPage(kPageObs, new ObsPage(state_, this));
		setPage(kPageStudio, new StudioPage(state_, this));
		setPage(kPageTier, new TierPage(state_, this));
		setPage(kPageRecording, new RecordingPage(state_, this));
		setStartId(kPageObs);
	}

	void accept() override
	{
		// Once: a second Finish (a double click, or CI's driver before the wizard is gone) must not back up, copy or
		// ask for the restart again.
		if (finished_) {
			return;
		}
		finished_ = true;
		try {
			finish();
		} catch (...) {
			blog(LOG_WARNING, "[certifried-bridge] first run: finishing the wizard failed");
		}
		markDone();
		QWizard::accept();
	}

	void reject() override
	{
		blog(LOG_INFO, "[certifried-bridge] first run: the wizard was closed%s",
		     state_->pluginLines.empty() ? " without changes" : " (only the plugins were copied)");
		markDone();
		QWizard::reject();
	}

private:
	void finish();
	// Shown once per config root (finished or closed): it does not open by itself again; the Tools menu still opens it.
	void markDone()
	{
		if (!markFirstRunDone(state_->ctx.configRoot)) {
			blog(LOG_WARNING, "[certifried-bridge] first run: the done mark could not be saved");
		}
	}

	std::shared_ptr<WizardState> state_;
	bool finished_ = false;
};

void Wizard::finish()
{
	WizardState &s = *state_;
	std::vector<std::string> lines = s.studioLines;
	lines.insert(lines.end(), s.pluginLines.begin(), s.pluginLines.end());

	// Spec 10.7: before any import, a backup of the config root.
	QApplication::setOverrideCursor(Qt::WaitCursor);
	BackupResult backup;
	try {
		backup = backupConfigRoot(s.ctx.configRoot, localNow());
	} catch (...) {
		backup.ok = false;
	}
	QApplication::restoreOverrideCursor();
	if (!backup.ok) {
		blog(LOG_WARNING, "[certifried-bridge] first run: the backup failed; nothing is imported");
		showBox(QMessageBox::Warning,
			QStringLiteral("Your CertiFried Studio settings could not be backed up, so nothing was brought "
				       "over and nothing was changed. Close any program that may be using the settings "
				       "folder, then bring your OBS Studio setup over with CertiFried Studio's Setup "
				       "(\"Copy my OBS Studio settings\")."));
		return;
	}
	if (!backup.name.empty()) {
		blog(LOG_INFO, "[certifried-bridge] first run: backup %s made%s (%zu older removed)", backup.name.c_str(),
		     backup.browserPartial ? ", without some browser files that were in use" : "", backup.pruned.size());
	}

	// Plugins a user can write: now, as this user (they do not depend on the app being closed). The elevated helper, if
	// any, ran on page 1 on the person's click.
	if (s.plugins.mode == PluginCopyMode::Copy && !s.pluginsChosen.empty()) {
		std::vector<std::wstring> failed;
		int copied = 0, there = 0;
		for (const std::wstring &name : s.pluginsChosen) {
			switch (copyPlugin(s.obs.programDir, name, s.plugins.target, s.plugins.portable)) {
			case PluginCopyStatus::Copied:
				++copied;
				break;
			case PluginCopyStatus::AlreadyThere:
				++there;
				break;
			case PluginCopyStatus::Failed:
				failed.push_back(name);
				break;
			}
		}
		blog(LOG_INFO, "[certifried-bridge] first run: %d plugin(s) copied, %d already there, %zu failed", copied,
		     there, failed.size());
		s.pluginsCopied += static_cast<std::size_t>(copied);
		if (copied > 0) {
			lines.push_back(std::to_string(copied) + " plugin(s) from OBS Studio were copied to " +
					toUtf8(s.plugins.target.wstring()) + ".");
		}
		if (!failed.empty()) {
			lines.push_back(manualPluginSteps(failed, s.obs.programDir.wstring(), s.plugins.target.wstring(),
							  s.plugins.portable));
		}
	} else if ((s.plugins.mode == PluginCopyMode::Manual && s.pluginLines.empty()) ||
		   s.plugins.mode == PluginCopyMode::Elevate) {
		// The elevated copy was not offered (CI) or not clicked: the list and the manual steps in the summary.
		lines.push_back(manualPluginSteps(s.plugins.offered(), s.obs.programDir.wstring(),
						  s.plugins.target.wstring(), s.plugins.portable));
	}

	PendingPlan plan;
	plan.copySettings = s.copySettings;
	plan.applyTier = s.applyTier && s.recommendation.has_value();
	plan.hybridMp4 = s.hybridMp4;
	if (plan.applyTier) {
		plan.recommendation = s.recommendation;
	}
	plan.importedProfile = s.importedProfile;
	plan.shrinkCanvas = plan.applyTier && s.shrinkCanvas;
	const bool needsClose = planNeedsClose(plan);
	if (!restartAfterFinish(plan, s.pluginsCopied)) {
		logLines(lines);
		if (!lines.empty()) {
			showBox(QMessageBox::Information, joined(lines));
		}
		blog(LOG_INFO, "[certifried-bridge] first run: done (nothing to apply, no restart)");
		return;
	}

	// The summary (and the plan, when there is one) waits in first-run.json for the restart.
	NextStart next;
	if (needsClose) {
		next.pending = plan;
	}
	next.lines = lines;
	if (!writeNextStart(s.ctx.configRoot, next)) {
		blog(LOG_WARNING, "[certifried-bridge] first run: the plan could not be saved; nothing is imported");
		showBox(QMessageBox::Warning,
			QStringLiteral("Your choices could not be saved, so nothing was brought over. The settings "
				       "folder may be read-only or full."));
		return;
	}
	if (needsClose) {
		g_planThisSession = true;
		blog(LOG_INFO,
		     "[certifried-bridge] first run: plan saved (copy %s, apply tier %s, hybrid MP4 %s); restarting",
		     plan.copySettings ? "yes" : "no", plan.applyTier ? "yes" : "no", plan.hybridMp4 ? "yes" : "no");
	} else {
		blog(LOG_INFO, "[certifried-bridge] first run: %zu plugin(s) copied; restarting so they load",
		     s.pluginsCopied);
	}

	// Once every browser dock's browser has been made (Task 4.4a), OBS's own restart (restartNow).
	if (s.acceptAll) {
		smokeCloseWhileLoading([](QPointer<NeverAnswers> server) { requestRestart(server); });
	} else {
		requestRestart(nullptr);
	}
}

const char *modeName(WizardMode mode, bool menu)
{
	if (menu) {
		return "from the Tools menu";
	}
	return mode == WizardMode::AfterSetupCopy ? "after Setup copied OBS Studio's settings" : "first run";
}

void openWizard(WizardMode mode, bool menu)
{
	if (g_wizard || g_ctx.configRoot.empty() || mode == WizardMode::None) {
		return;
	}
	g_openedThisSession = true;
	auto state = std::make_shared<WizardState>();
	state->ctx = g_ctx;
	state->mode = mode;
	state->acceptAll = acceptAllMode();
	state->obs = findObsSource(state->acceptAll);
	state->plugins = findPlugins(state->obs, g_ctx, state->acceptAll);

	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	auto *wizard = new Wizard(state, main);
	wizard->setAttribute(Qt::WA_DeleteOnClose);
	wizard->setWindowModality(Qt::WindowModal);
	g_wizard = wizard;
	wizard->show();
	blog(LOG_INFO,
	     "[certifried-bridge] first run: the wizard opened (%s; OBS Studio settings %s, %zu plugin(s) offered, plugin "
	     "folder %s)",
	     modeName(mode, menu), state->obs.settingsFound ? "found" : "not found", state->plugins.offered().size(),
	     state->plugins.mode == PluginCopyMode::Manual    ? "needs an administrator (manual steps)"
	     : state->plugins.mode == PluginCopyMode::Elevate ? "needs an administrator (copy offered with Windows' permission)"
							      : "writable or not needed");

	if (state->acceptAll) {
		// CI: every page's "yes" (the pages preselect it), then Next or Finish, once each page is ready.
		auto *driver = new QTimer(wizard);
		driver->setInterval(500);
		QPointer<QWizard> w = wizard;
		QObject::connect(driver, &QTimer::timeout, wizard, [w, state, driver]() {
			if (!w || !w->isVisible()) {
				driver->stop();
				return;
			}
			if (w->currentId() == kPageStudio && !state->studioDone) {
				return;
			}
			// Only the CI case that forces access denied: the elevated copy, as the person's click would.
			if (w->currentId() == kPageObs && state->plugins.smokeElevate &&
			    state->plugins.mode == PluginCopyMode::Elevate) {
				if (auto *page = dynamic_cast<ObsPage *>(w->page(kPageObs))) {
					page->copyElevated();
				}
				return;
			}
			if (w->nextId() != -1) {
				w->next(); // validates the page first, as the Next button does
			} else if (w->validateCurrentPage()) {
				driver->stop();
				w->accept(); // as the Finish button does
			}
		});
		driver->start();
	}
}

void procFirstRun(void *, calldata_t *cd)
{
	bool shown = false;
	try {
		const bool ui = qApp && QThread::currentThread() == qApp->thread();
		// A config root the wizard already ran for (OBS's first-run flag reset by hand): OBS's own wizard instead.
		if (ui && !g_ctx.configRoot.empty() && !g_wizard &&
		    firstRunWizardMode(true, setupCopiedObs(g_ctx.configRoot), firstRunDone(g_ctx.configRoot)) ==
			    WizardMode::Full) {
			g_openedThisSession = true;
			QTimer::singleShot(0, qApp, []() {
				try {
					openWizard(WizardMode::Full, false);
				} catch (...) {
					blog(LOG_WARNING, "[certifried-bridge] first run: the wizard could not open");
				}
			});
			shown = true;
		}
	} catch (...) {
		shown = false;
	}
	calldata_set_bool(cd, "shown", shown);
}

} // namespace

void onModuleLoad(Context ctx)
{
	g_ctx = std::move(ctx);
	proc_handler_add(obs_get_proc_handler(), "void cf_first_run(out bool shown)", procFirstRun, nullptr);
	if (g_ctx.configRoot.empty()) {
		return;
	}
	try {
		auto next = readNextStart(g_ctx.configRoot);
		if (!next) {
			return;
		}
		if (next->pending) {
			// The session that made it never reached its close: dropped, never applied over what was made since.
			*next = dropUnfinishedPlan(*next);
			blog(LOG_WARNING, "[certifried-bridge] first run: a plan from a session that did not close normally was "
					  "dropped; nothing was applied");
			if (!writeNextStart(g_ctx.configRoot, *next)) {
				blog(LOG_WARNING, "[certifried-bridge] first run: the summary could not be saved");
			}
			return;
		}
		if (next->browserPending) {
			// Before the browser starts (OBS starts it after every module has loaded): OBS Studio's browser dock
			// profile, without its caches. One attempt: a failure is said, never retried in a loop.
			const bool ok = copyBrowserProfile(stockSettingsDir(), g_ctx.configRoot);
			next->browserPending = false;
			next->lines.push_back(ok ? "Your browser docks' logins were brought over from OBS Studio."
						 : "Your browser docks' logins could not be brought over from OBS Studio; "
						   "log in again in those docks.");
			blog(ok ? LOG_INFO : LOG_WARNING, "[certifried-bridge] first run: the browser dock profile %s",
			     ok ? "was copied" : "could not be copied");
			if (!writeNextStart(g_ctx.configRoot, *next)) {
				blog(LOG_WARNING, "[certifried-bridge] first run: the summary could not be saved");
			}
		}
	} catch (...) {
		blog(LOG_WARNING, "[certifried-bridge] first run: the start-up step failed");
	}
}

void onFinishedLoading()
{
	if (g_ctx.configRoot.empty()) {
		return;
	}
	try {
		const auto next = readNextStart(g_ctx.configRoot);
		if (next && !next->pending && !next->browserPending) {
			logLines(next->lines);
			if (!next->lines.empty()) {
				showBox(QMessageBox::Information,
					QStringLiteral("Your first-run setup is done.\n\n") + joined(next->lines));
			}
			removeNextStart(g_ctx.configRoot);
			blog(LOG_INFO, "[certifried-bridge] first run: done");
		}
		// Ruling C1: Setup copied OBS Studio's settings, so OBS saw no first run; the wizard opens once without the copy.
		if (!g_openedThisSession && !g_wizard &&
		    firstRunWizardMode(false, setupCopiedObs(g_ctx.configRoot), firstRunDone(g_ctx.configRoot)) ==
			    WizardMode::AfterSetupCopy) {
			g_openedThisSession = true;
			QTimer::singleShot(0, qApp, []() {
				try {
					openWizard(WizardMode::AfterSetupCopy, false);
				} catch (...) {
					blog(LOG_WARNING, "[certifried-bridge] first run: the wizard could not open");
				}
			});
		}
	} catch (...) {
		blog(LOG_WARNING, "[certifried-bridge] first run: the summary could not be shown");
	}
}

void openFromMenu()
{
	try {
		if (g_wizard) {
			g_wizard->raise();
			g_wizard->activateWindow();
			return;
		}
		openWizard(WizardMode::Full, true);
	} catch (...) {
		blog(LOG_WARNING, "[certifried-bridge] first run: the wizard could not open");
	}
}

void onExit()
{
	if (g_ctx.configRoot.empty()) {
		return;
	}
	try {
		if (!g_planThisSession) {
			return; // a plan from an earlier session was dropped at this start (onModuleLoad)
		}
		const auto next = readNextStart(g_ctx.configRoot);
		if (!next || !next->pending) {
			return;
		}
		g_planThisSession = false;
		const PendingPlan plan = *next->pending;
		// Marked as taken before anything is copied: a plan is never applied twice (a second copy would overwrite
		// what the person changed since). If the mark cannot be written, nothing happens now; the next close tries.
		NextStart taken = *next;
		taken.pending.reset();
		taken.lines.push_back("CertiFried Studio closed while it brought your settings in, so part of it may be "
				      "missing. Your settings from before are in the backups folder.");
		if (!writeNextStart(g_ctx.configRoot, taken)) {
			blog(LOG_WARNING, "[certifried-bridge] first run: the plan could not be marked; it waits for the "
					  "next close");
			return;
		}
		std::vector<std::string> encoders;
		const char *id = nullptr;
		for (size_t i = 0; i < 512 && obs_enum_encoder_types(i, &id); ++i) {
			if (id) {
				encoders.emplace_back(id);
			}
		}
		blog(LOG_INFO, "[certifried-bridge] first run: applying the plan");
		const CloseResult r = applyPlanAtClose(plan, stockSettingsDir(), g_ctx.configRoot, encoders);
		if (r.copied && g_ctx.settingsCopied) {
			// OBS Studio's user.ini (and its dock layout) replaced the app's: the CertiFried docks are placed again.
			g_ctx.settingsCopied();
		}
		NextStart done = *next;
		done.pending.reset();
		done.browserPending = r.browserPending;
		done.lines.insert(done.lines.end(), r.lines.begin(), r.lines.end());
		logLines(r.lines);
		if (!writeNextStart(g_ctx.configRoot, done)) {
			blog(LOG_WARNING, "[certifried-bridge] first run: the summary could not be saved");
		}
		blog(LOG_INFO, "[certifried-bridge] first run: the plan was applied (OBS Studio settings %s)",
		     r.copied ? "copied" : "not copied");
	} catch (...) {
		blog(LOG_WARNING, "[certifried-bridge] first run: applying the plan failed");
	}
}

} // namespace cf::firstrun
