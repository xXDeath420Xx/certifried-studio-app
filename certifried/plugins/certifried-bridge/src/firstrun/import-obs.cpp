// Page 1, "Bring over your OBS Studio setup" (Task 4.1): what OBS Studio has on this PC, and the person's choice. The
// copy itself happens when the app closes (import-files.hpp applyPlanAtClose); the plugins are copied at Finish
// (wizard.cpp). OBS Studio's folders are only read here.

#include "firstrun/import-files.hpp"
#include "firstrun/pages.hpp"

#include <QCheckBox>
#include <QCoreApplication>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

#include <obs-module.h>

#include <objbase.h>
#include <shlobj.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <thread>

namespace cf::firstrun {

namespace fs = std::filesystem;

namespace {

// Final review m4: the elevated copy's worker posts its outcome to the UI thread only while the gate is open
// (closeElevatedCopies at OBS_FRONTEND_EVENT_EXIT shuts it, before Qt goes). Never freed: a detached worker may finish
// at any time before the process ends.
struct ElevatedGate {
	std::mutex mutex;
	bool open = true;
};
ElevatedGate &elevatedGate()
{
	static ElevatedGate *gate = new ElevatedGate();
	return *gate;
}

// Any thread (blog is).
void logElevatedOutcome(ElevatedCopy outcome, size_t copied, size_t asked)
{
	blog(LOG_INFO, "[certifried-bridge] first run: elevated plugin copy: %s, %zu of %zu copied",
	     outcome == ElevatedCopy::Copied     ? "copied"
	     : outcome == ElevatedCopy::Partial  ? "partly copied"
	     : outcome == ElevatedCopy::Declined ? "declined"
						 : "failed",
	     copied, asked);
}

// A detached worker runs this module's code, so the module stays loaded until the process ends (as the performance
// guard and the browser docks' barrier do).
bool pinThisModule()
{
	HMODULE self = nullptr;
	return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
				  reinterpret_cast<LPCWSTR>(&pinThisModule), &self) != FALSE;
}

fs::path knownFolder(REFKNOWNFOLDERID id)
{
	PWSTR raw = nullptr;
	fs::path out;
	if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw)) && raw) {
		out = raw;
	}
	CoTaskMemFree(raw);
	return out;
}

// An environment variable as a path, only when it is an absolute local folder path.
fs::path envFolder(const wchar_t *name)
{
	wchar_t buf[1024];
	const DWORD n = GetEnvironmentVariableW(name, buf, 1024);
	if (n == 0 || n >= 1024) {
		return fs::path();
	}
	const fs::path p(std::wstring(buf, n));
	return p.is_absolute() ? p : fs::path();
}

bool envIs(const wchar_t *name, const wchar_t *value)
{
	wchar_t buf[64];
	const DWORD n = GetEnvironmentVariableW(name, buf, 64);
	return n > 0 && n < 64 && std::wstring(buf, n) == value;
}

bool isDirectory(const fs::path &p)
{
	const DWORD a = GetFileAttributesW(p.c_str());
	return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

// OBS Studio's installer records its folder as the default value of HKLM\SOFTWARE\OBS Studio.
fs::path registryProgramDir(REGSAM view)
{
	wchar_t buf[1024];
	DWORD size = sizeof(buf);
	if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\OBS Studio", nullptr, RRF_RT_REG_SZ | view, nullptr, buf,
			 &size) != ERROR_SUCCESS) {
		return fs::path();
	}
	buf[1023] = L'\0';
	return fs::path(buf);
}

// A usable stock OBS Studio program folder: absolute, local or UNC, with bin\64bit\obs64.exe, and not this app's folder.
bool usableProgramDir(const fs::path &dir, const fs::path &appDir)
{
	if (dir.empty() || !dir.is_absolute() || dir.wstring().size() > 260) {
		return false;
	}
	std::error_code ec;
	if (!fs::is_regular_file(dir / L"bin" / L"64bit" / L"obs64.exe", ec)) {
		return false;
	}
	const fs::path a = fs::weakly_canonical(dir, ec);
	const fs::path b = fs::weakly_canonical(appDir, ec);
	return _wcsicmp(a.c_str(), b.c_str()) != 0;
}

} // namespace

std::vector<std::wstring> PluginOffer::offered() const
{
	std::vector<std::wstring> out;
	for (const PluginChoice &c : choices) {
		if (c.verdict == PluginVerdict::Offer) {
			out.push_back(c.name);
		}
	}
	return out;
}

ObsSource findObsSource(bool acceptAll)
{
	ObsSource s;
	const fs::path roaming = knownFolder(FOLDERID_RoamingAppData);
	if (!roaming.empty()) {
		s.settingsDir = roaming / L"obs-studio";
		s.settingsFound = isDirectory(s.settingsDir);
	}
	fs::path program = acceptAll ? envFolder(L"CF_SMOKE_OBS_PROGRAM_DIR") : fs::path();
	if (program.empty()) {
		program = registryProgramDir(RRF_SUBKEY_WOW6464KEY);
	}
	if (program.empty()) {
		program = registryProgramDir(RRF_SUBKEY_WOW6432KEY);
	}
	if (program.empty()) {
		const fs::path pf = knownFolder(FOLDERID_ProgramFiles);
		if (!pf.empty()) {
			program = pf / L"obs-studio";
		}
	}
	s.programDir = program;
	return s;
}

PluginOffer findPlugins(const ObsSource &obs, const Context &ctx, bool acceptAll)
{
	PluginOffer p;
	p.portable = ctx.portable;
	p.target = acceptAll ? envFolder(L"CF_SMOKE_PLUGIN_TARGET") : fs::path();
	if (p.target.empty()) {
		if (ctx.portable) {
			p.target = ctx.appDir / L"plugins"; // OBS's portable plugin folder (../../plugins/<name>)
		} else {
			const fs::path programData = knownFolder(FOLDERID_ProgramData);
			if (!programData.empty()) {
				p.target = programData / L"obs-studio" / L"plugins";
			}
		}
	}
	if (p.target.empty() || !usableProgramDir(obs.programDir, ctx.appDir)) {
		return p;
	}
	// OBS's own modules: this app's own obs-plugins\64bit and core\ (the official package's), plus older names.
	std::vector<std::wstring> own = dllStems(listDirectory(ctx.appDir / L"obs-plugins" / L"64bit"));
	for (const ListedEntry &e : listDirectory(ctx.appDir / L"core")) {
		if (e.directory) {
			own.push_back(e.name);
		}
	}
	std::vector<PluginCandidate> stock;
	const fs::path bin = obs.programDir / L"obs-plugins" / L"64bit";
	for (const std::wstring &name : dllStems(listDirectory(bin))) {
		PluginCandidate c{name, false, false};
		if (safePluginName(name)) {
			c.module = isObsModuleFile(bin / (name + L".dll"));
			c.hasData = isDirectory(obs.programDir / L"data" / L"obs-plugins" / name);
		}
		stock.push_back(std::move(c));
	}
	p.choices = classifyPlugins(stock, own, listDirectory(p.target));
	p.smokeElevate = acceptAll && envIs(L"CF_SMOKE_PLUGIN_UNELEVATED", L"denied");
	p.writable = !p.smokeElevate && folderWritable(p.target);
	// A plain accept-all run never offers the elevated helper (nobody could answer Windows' prompt); only the CI case
	// that forces the access-denied answer does.
	p.mode = pluginCopyMode(p.offered().size(), p.writable, !acceptAll || p.smokeElevate);
	if (p.smokeElevate) {
		blog(LOG_INFO, "[certifried-bridge] first run: test switch: the unelevated plugin copy reports access denied");
	}
	return p;
}

namespace {

std::optional<std::string> currentProfileIniIn(const fs::path &root)
{
	const std::string userIni = readFileCapped(root / L"user.ini", 1024 * 1024).value_or("");
	const std::string globalIni = readFileCapped(root / L"global.ini", 1024 * 1024).value_or("");
	const auto dir = currentProfileDir(userIni, globalIni);
	if (!dir) {
		return std::nullopt;
	}
	return readFileCapped(root / L"basic" / L"profiles" / fromUtf8(*dir) / L"basic.ini", 1024 * 1024);
}

} // namespace

std::optional<std::string> stockCurrentProfileIni(const ObsSource &obs)
{
	return obs.settingsFound ? currentProfileIniIn(obs.settingsDir) : std::nullopt;
}

std::optional<std::string> ownCurrentProfileIni(const fs::path &configRoot)
{
	return currentProfileIniIn(configRoot);
}

// ---------------------------------------------------------------- the page

ObsPage::ObsPage(std::shared_ptr<WizardState> state, QWidget *parent) : QWizardPage(parent), state_(std::move(state))
{
	setTitle(QStringLiteral("Bring over your OBS Studio setup"));
	auto *layout = new QVBoxLayout(this);
	const WizardState &s = *state_;
	if (s.mode == WizardMode::AfterSetupCopy) {
		auto *done = new QLabel(QStringLiteral("CertiFried Studio's Setup already copied your OBS Studio scenes, "
						       "profiles, plugin settings and scripts, so they are not copied again "
						       "here. OBS Studio itself was not changed."),
					this);
		done->setWordWrap(true);
		layout->addWidget(done);
	} else if (s.obs.settingsFound) {
		copy_ = new QCheckBox(QStringLiteral("Copy my OBS Studio scenes, profiles, plugin settings and scripts"), this);
		copy_->setChecked(true);
		layout->addWidget(copy_);
		auto *note = new QLabel(QStringLiteral("They are copied, never moved: OBS Studio itself is not changed. "
						       "CertiFried Studio restarts once at the end of this wizard to load "
						       "them."),
					this);
		note->setWordWrap(true);
		layout->addWidget(note);
	} else {
		auto *none = new QLabel(QStringLiteral("OBS Studio's settings were not found on this PC, so there is "
						       "nothing to copy."),
					this);
		none->setWordWrap(true);
		layout->addWidget(none);
	}

	const std::vector<std::wstring> offered = s.plugins.offered();
	if (!offered.empty()) {
		auto *head = new QLabel(QStringLiteral("Plugins you added to OBS Studio:"), this);
		layout->addWidget(head);
		plugins_ = new QListWidget(this);
		for (const std::wstring &name : offered) {
			auto *item = new QListWidgetItem(QString::fromStdWString(name), plugins_);
			if (s.plugins.mode == PluginCopyMode::Copy || s.plugins.mode == PluginCopyMode::Elevate) {
				item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
				item->setCheckState(Qt::Checked);
			}
		}
		layout->addWidget(plugins_);
		QString where = QString::fromStdWString(s.plugins.target.wstring());
		if (s.plugins.mode == PluginCopyMode::Copy) {
			auto *note = new QLabel(QStringLiteral("The ticked plugins are copied to %1, where both CertiFried "
							       "Studio and OBS Studio find them. A plugin made for another "
							       "OBS version can make the app unstable; Safe Mode starts "
							       "without them.")
							.arg(where),
						this);
			note->setWordWrap(true);
			layout->addWidget(note);
		} else {
			const bool elevate = s.plugins.mode == PluginCopyMode::Elevate;
			auto *note = new QLabel(
				elevate ? QStringLiteral("Windows only lets an administrator add plugins to %1. CertiFried "
							 "Studio can copy the ticked ones with Windows' permission: only "
							 "the files are copied that way, the app itself stays as it is.")
						  .arg(where)
					: QStringLiteral("Windows only lets an administrator add plugins to %1, so "
							 "CertiFried Studio does not copy them. To add them by hand:")
						  .arg(where),
				this);
			note->setWordWrap(true);
			layout->addWidget(note);
			if (elevate) {
				elevate_ = new QPushButton(QStringLiteral("Copy plugins (Windows will ask for permission)"),
							   this);
				layout->addWidget(elevate_);
				QObject::connect(elevate_, &QPushButton::clicked, this, [this]() {
					try {
						copyElevated();
					} catch (...) {
						blog(LOG_WARNING, "[certifried-bridge] first run: the elevated plugin copy failed");
					}
				});
				elevateResult_ = new QLabel(this);
				elevateResult_->setWordWrap(true);
				elevateResult_->hide();
				layout->addWidget(elevateResult_);
			}
			steps_ = new QPlainTextEdit(this);
			steps_->setReadOnly(true);
			steps_->setPlainText(QString::fromStdString(manualPluginSteps(
				offered, s.obs.programDir.wstring(), s.plugins.target.wstring(), s.plugins.portable)));
			steps_->setVisible(!elevate);
			layout->addWidget(steps_);
		}
	}
	std::wstring helpers, there;
	for (const PluginChoice &c : s.plugins.choices) {
		if (c.verdict == PluginVerdict::NotAModule) {
			helpers += (helpers.empty() ? L"" : L", ") + c.name;
		} else if (c.verdict == PluginVerdict::AlreadyThere) {
			there += (there.empty() ? L"" : L", ") + c.name;
		}
	}
	if (!there.empty()) {
		auto *l = new QLabel(QStringLiteral("Already in the plugin folder (left as they are): %1")
					     .arg(QString::fromStdWString(there)),
				     this);
		l->setWordWrap(true);
		layout->addWidget(l);
	}
	if (!helpers.empty()) {
		auto *l = new QLabel(QStringLiteral("Files that are not plugins themselves (not copied; a plugin may need "
						    "them next to it): %1")
					     .arg(QString::fromStdWString(helpers)),
				     this);
		l->setWordWrap(true);
		layout->addWidget(l);
	}
	layout->addStretch(1);
}

std::vector<std::wstring> ObsPage::checkedPlugins() const
{
	std::vector<std::wstring> out;
	if (!plugins_) {
		return out;
	}
	for (int i = 0; i < plugins_->count(); ++i) {
		const QListWidgetItem *item = plugins_->item(i);
		if ((item->flags() & Qt::ItemIsUserCheckable) && item->checkState() == Qt::Checked) {
			out.push_back(item->text().toStdWString());
		}
	}
	return out;
}

void closeElevatedCopies()
{
	std::lock_guard<std::mutex> lock(elevatedGate().mutex);
	elevatedGate().open = false;
}

// Revised ruling: ONE elevated helper (robocopy through ShellExecuteExW "runas") copies only the files; the app is never
// elevated. Declined or failed: the manual steps for what is still missing. Only on the person's click. Final review
// m4: on a worker, so the UI thread never waits for Windows' prompt or the copy.
void ObsPage::copyElevated()
{
	WizardState &s = *state_;
	if ((s.acceptAll && !s.plugins.smokeElevate) || s.plugins.mode != PluginCopyMode::Elevate) {
		return;
	}
	// Once: a second click (or CI's driver) must not start a second helper.
	if (copying_ || !elevate_ || !elevate_->isEnabled()) {
		return;
	}
	const std::vector<std::wstring> names = checkedPlugins();
	if (names.empty()) {
		return;
	}
	elevate_->setEnabled(false);
	plugins_->setEnabled(false);
	copying_ = true;
	elevateResult_->setText(QStringLiteral("Copying the plugins: Windows asks for permission first. CertiFried Studio "
					       "keeps running meanwhile; Next waits until the copy is done."));
	elevateResult_->show();
	if (!pinThisModule()) {
		blog(LOG_WARNING, "[certifried-bridge] first run: this module could not be kept loaded (error %lu)",
		     GetLastError());
	}
	const fs::path programDir = s.obs.programDir;
	const fs::path target = s.plugins.target;
	const HWND owner = reinterpret_cast<HWND>(window()->winId());
	QPointer<ObsPage> page(this);
	try {
		std::thread([programDir, target, names, owner, page]() {
			ElevatedCopy outcome = ElevatedCopy::Failed;
			std::vector<std::wstring> copied;
			try {
				// ShellExecuteExW wants COM on its thread.
				const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
				outcome = copyPluginsElevated(
					programDir, names, target,
					[owner](const std::wstring &exe, const std::wstring &args) {
						return runElevated(exe, args, {}, owner);
					},
					&copied);
				if (SUCCEEDED(co)) {
					CoUninitialize();
				}
			} catch (...) {
				outcome = ElevatedCopy::Failed;
				copied.clear();
			}
			logElevatedOutcome(outcome, copied.size(), names.size());
			try {
				std::lock_guard<std::mutex> lock(elevatedGate().mutex);
				if (!elevatedGate().open || !qApp) {
					return; // the app is closing
				}
				QMetaObject::invokeMethod(
					qApp,
					[page, outcome, copied, names]() {
						try {
							if (page) {
								page->elevatedDone(outcome, copied, names);
							}
						} catch (...) {
							blog(LOG_WARNING,
							     "[certifried-bridge] first run: the elevated plugin copy's result "
							     "could not be shown");
						}
					},
					Qt::QueuedConnection);
			} catch (...) {
			}
		}).detach();
	} catch (...) {
		// No worker: nothing was started, so this is a plain failure the page can show now.
		logElevatedOutcome(ElevatedCopy::Failed, 0, names.size());
		elevatedDone(ElevatedCopy::Failed, {}, names);
	}
}

void ObsPage::elevatedDone(ElevatedCopy outcome, const std::vector<std::wstring> &copied,
			   const std::vector<std::wstring> &names)
{
	copying_ = false;
	WizardState &s = *state_;
	std::vector<std::wstring> missing;
	for (const std::wstring &n : names) {
		if (std::find(copied.begin(), copied.end(), n) == copied.end()) {
			missing.push_back(n);
		}
	}
	const std::vector<std::string> lines = elevatedCopyLines(outcome, copied, missing, s.obs.programDir.wstring(),
								 s.plugins.target.wstring());
	s.pluginLines.insert(s.pluginLines.end(), lines.begin(), lines.end());
	s.pluginsCopied += copied.size();
	s.plugins.mode = afterElevatedCopy(outcome);
	QString text;
	for (size_t i = 0; i < lines.size(); ++i) {
		if (i + 1 == lines.size() && !missing.empty()) {
			steps_->setPlainText(QString::fromStdString(lines[i])); // the manual steps
			steps_->setVisible(true);
		} else {
			text += (text.isEmpty() ? QString() : QStringLiteral(" ")) + QString::fromStdString(lines[i]);
		}
	}
	elevateResult_->setText(text);
	elevateResult_->show();
	plugins_->setEnabled(false);
}

bool ObsPage::validatePage()
{
	if (copying_) {
		return false; // final review m4: the elevated copy's worker still runs; its result belongs to this page
	}
	WizardState &s = *state_;
	s.copySettings = copy_ && copy_->isChecked();
	s.pluginsChosen.clear();
	if (s.plugins.mode == PluginCopyMode::Copy) {
		s.pluginsChosen = checkedPlugins();
	}
	// The profile the app opens after the plan: the copied one, else its own (after Setup's copy: the copied one too).
	const auto ini = s.copySettings ? stockCurrentProfileIni(s.obs) : ownCurrentProfileIni(s.ctx.configRoot);
	s.offerHybrid = ini && plainMp4RecordingKey(*ini).has_value();
	// Task 4.4a: only a profile made by this first run is fresh; any other keeps its canvas when the tier is applied
	// (tierVideo).
	s.keepCanvas = profileKeepsCanvas(s.mode, s.fromMenu, s.copySettings, setupCopiedObs(s.ctx.configRoot));
	s.profileCanvas = ini ? profileCanvas(*ini) : std::nullopt;
	return true;
}

int ObsPage::nextId() const
{
	return kPageStudio;
}

} // namespace cf::firstrun
