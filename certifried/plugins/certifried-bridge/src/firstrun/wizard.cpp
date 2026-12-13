// The first-run wizard (Task 4.1): the proc cf_first_run (rule F01), the wizard itself and Finish, and what happens at
// the app's close and at the next start. See wizard.hpp for the whole flow.

#include "firstrun/wizard.hpp"

#include "firstrun/import-files.hpp"
#include "firstrun/pages.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QApplication>
#include <QMainWindow>
#include <QMessageBox>
#include <QPointer>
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
		QWizard::accept();
	}

	void reject() override
	{
		blog(LOG_INFO, "[certifried-bridge] first run: the wizard was closed without changes");
		QWizard::reject();
	}

private:
	void finish();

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
	if (!plan.copySettings && !plan.applyTier && !plan.hybridMp4) {
		logLines(lines);
		if (!lines.empty()) {
			showBox(QMessageBox::Information, joined(lines));
		}
		blog(LOG_INFO, "[certifried-bridge] first run: done (nothing to apply at close)");
		return;
	}

	NextStart next;
	next.pending = plan;
	next.lines = lines;
	if (!writeNextStart(s.ctx.configRoot, next)) {
		blog(LOG_WARNING, "[certifried-bridge] first run: the plan could not be saved; nothing is imported");
		showBox(QMessageBox::Warning,
			QStringLiteral("Your choices could not be saved, so nothing was brought over. The settings "
				       "folder may be read-only or full."));
		return;
	}
	blog(LOG_INFO, "[certifried-bridge] first run: plan saved (copy %s, apply tier %s, hybrid MP4 %s); restarting",
	     plan.copySettings ? "yes" : "no", plan.applyTier ? "yes" : "no", plan.hybridMp4 ? "yes" : "no");

	calldata_t cd;
	calldata_init(&cd);
	const bool restarting = proc_handler_call(obs_get_proc_handler(), "certifried_restart_app", &cd) &&
				calldata_bool(&cd, "done");
	calldata_free(&cd);
	if (!restarting) {
		blog(LOG_INFO, "[certifried-bridge] first run: no restart now; the plan is applied when the app closes");
		showBox(QMessageBox::Information,
			QStringLiteral("CertiFried Studio brings in your settings when it closes. Close it and open it "
				       "again when you are ready (not while you are live or recording)."));
	}
}

void openWizard()
{
	if (g_wizard || g_ctx.configRoot.empty()) {
		return;
	}
	auto state = std::make_shared<WizardState>();
	state->ctx = g_ctx;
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
	     "[certifried-bridge] first run: the wizard opened (OBS Studio settings %s, %zu plugin(s) offered, plugin "
	     "folder %s)",
	     state->obs.settingsFound ? "found" : "not found", state->plugins.offered().size(),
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
		if (ui && !g_ctx.configRoot.empty() && !g_wizard) {
			QTimer::singleShot(0, qApp, []() {
				try {
					openWizard();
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
			blog(LOG_INFO, "[certifried-bridge] first run: a plan from the last run waits; it is applied when "
				       "the app closes");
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
		if (!next || next->pending || next->browserPending) {
			return;
		}
		logLines(next->lines);
		if (!next->lines.empty()) {
			showBox(QMessageBox::Information, QStringLiteral("Your first-run setup is done.\n\n") + joined(next->lines));
		}
		removeNextStart(g_ctx.configRoot);
		blog(LOG_INFO, "[certifried-bridge] first run: done");
	} catch (...) {
		blog(LOG_WARNING, "[certifried-bridge] first run: the summary could not be shown");
	}
}

void onExit()
{
	if (g_ctx.configRoot.empty()) {
		return;
	}
	try {
		const auto next = readNextStart(g_ctx.configRoot);
		if (!next || !next->pending) {
			return;
		}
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
