#include "updater.hpp"
#include "detached-start.hpp"
#include "quit-words.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFuture>
#include <QFutureWatcher>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPromise>
#include <QThreadPool>
#include <QUrl>

#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>

#include <memory>
#include <vector>

#ifndef CF_UPDATE_REPO
#error "CF_UPDATE_REPO must be defined by CMake (<owner>/<repo>)"
#endif

namespace cf {

namespace fs = std::filesystem;

bool closeHidesToTrayNow()
{
	config_t *cfg = obs_frontend_get_user_config();
	return cfg && closeHidesToTray(config_get_bool(cfg, "BasicWindow", "CfCloseToTray"),
				       config_get_bool(cfg, "BasicWindow", "SysTrayEnabled"));
}

namespace {

constexpr qint64 kCheckIntervalSecs = 6 * 60 * 60;
constexpr int kDueCheckTimerMs = 30 * 60 * 1000; // re-evaluates "6 h since the last check"
constexpr int kApiTimeoutMs = 60 * 1000;
constexpr int kDownloadStallTimeoutMs = 5 * 60 * 1000;
constexpr qint64 kMaxReleasesJsonBytes = 8 * 1024 * 1024;
constexpr qint64 kMaxInstallerBytes = 1024LL * 1024 * 1024;

// The installer's arguments are update-store.hpp installerArguments(): /RELAUNCH=1 makes certifried-studio.iss start
// the app again when it is done (R29), as the original user. Per-user installs: never elevated. Per-machine installs
// (Task 3.4): /ALLUSERS, and Setup asks Windows for administrator rights itself (its own UAC prompt).

// Inno Setup's uninstall entry of an all-users install (AppId in certifried-studio.iss + "_is1"), 64-bit view.
constexpr const wchar_t *kUninstallKey =
	L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{8F3C2A51-6B7D-4E2F-9A10-3C5D7E9B1F42}_is1";

// <app>\bin\64bit\certifried-studio.exe -> <app>; empty when Windows cannot say.
std::wstring appDirectory()
{
	std::vector<wchar_t> buf(32768);
	const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
	if (n == 0 || n >= buf.size()) {
		return {};
	}
	std::vector<wchar_t> longBuf(32768);
	const DWORD ln = GetLongPathNameW(buf.data(), longBuf.data(), static_cast<DWORD>(longBuf.size()));
	const fs::path exe = ln > 0 && ln < longBuf.size() ? std::wstring(longBuf.data(), ln)
							   : std::wstring(buf.data(), n);
	return exe.parent_path().parent_path().parent_path().wstring();
}

std::wstring knownFolder(REFKNOWNFOLDERID id)
{
	PWSTR raw = nullptr;
	std::wstring out;
	if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw)) && raw) {
		out = raw;
	}
	CoTaskMemFree(raw);
	return out;
}

std::wstring hklmInstallLocation()
{
	wchar_t buf[2048] = {};
	DWORD size = sizeof(buf) - sizeof(wchar_t);
	DWORD type = 0;
	if (RegGetValueW(HKEY_LOCAL_MACHINE, kUninstallKey, L"InstallLocation", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
			 &type, buf, &size) != ERROR_SUCCESS) {
		return {};
	}
	return buf;
}

// Process creation time as a FILETIME value; 0 when unknown.
std::int64_t processCreated(DWORD pid)
{
	HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!h) {
		return 0;
	}
	FILETIME created{}, exited{}, kernel{}, user{};
	std::int64_t out = 0;
	if (GetProcessTimes(h, &created, &exited, &kernel, &user)) {
		out = static_cast<std::int64_t>((static_cast<std::uint64_t>(created.dwHighDateTime) << 32) |
						created.dwLowDateTime);
	}
	CloseHandle(h);
	return out;
}

// The Setup the attempt started still runs (same pid and creation time, not exited). Unknown (an older record): true,
// so the old "wait for the log" behaviour stays.
bool setupStillRunning(const InstallAttempt &a)
{
	if (a.setupPid == 0 || a.setupCreated == 0) {
		return true;
	}
	HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, a.setupPid);
	if (!h) {
		return GetLastError() == ERROR_ACCESS_DENIED; // exists, but cannot be opened: assume it is Setup
	}
	DWORD code = 0;
	const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
	CloseHandle(h);
	return alive && processCreated(a.setupPid) == a.setupCreated;
}

QString qpath(const fs::path &p)
{
	return QString::fromStdWString(p.wstring());
}

std::string u8(const fs::path &p)
{
	return p.u8string();
}

QString qversion(const CfVersion &v)
{
	return QString::fromStdString(formatVersion(v));
}

// Only GitHub over https: api.github.com for the release list, github.com for the asset URL the
// API returns, and the two hosts GitHub redirects release downloads to.
bool isAllowedHost(const QUrl &url)
{
	if (url.scheme() != QLatin1String("https")) {
		return false;
	}
	const QString host = url.host().toLower();
	return host == QLatin1String("api.github.com") || host == QLatin1String("github.com") ||
	       host == QLatin1String("objects.githubusercontent.com") ||
	       host == QLatin1String("release-assets.githubusercontent.com");
}

QNetworkRequest makeRequest(const QUrl &url, int timeoutMs)
{
	QNetworkRequest req(url);
	req.setRawHeader("User-Agent", "CertiFried-Studio-Updater");
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy);
	req.setTransferTimeout(timeoutMs);
	return req;
}

// Redirects are followed only to allowed hosts; anything else aborts the request.
void guardRedirects(QNetworkReply *reply)
{
	QObject::connect(reply, &QNetworkReply::redirected, reply, [reply](const QUrl &target) {
		if (isAllowedHost(target)) {
			emit reply->redirectAllowed();
		} else {
			blog(LOG_WARNING, "[certifried-bridge] refused redirect to a non-GitHub host");
			reply->abort();
		}
	});
}

// verifyFileSha256 on a pool thread. Qt Concurrent is not in the official package, so this uses
// QPromise + QThreadPool from Qt Core.
QFuture<bool> hashInBackground(std::string path, std::string sha256)
{
	auto promise = std::make_shared<QPromise<bool>>();
	QFuture<bool> future = promise->future();
	promise->start();
	QThreadPool::globalInstance()->start([promise, path = std::move(path), sha256 = std::move(sha256)]() {
		promise->addResult(verifyFileSha256(path, sha256));
		promise->finish();
	});
	return future;
}

} // namespace

Updater::Updater(const fs::path &pluginConfigDir, const fs::path &configRoot, const CfVersion &current, bool portable,
		 QObject *parent)
	: QObject(parent),
	  pluginDir_(pluginConfigDir),
	  pendingDir_(pluginConfigDir / "pending"),
	  pendingJson_(pluginConfigDir / "pending.json"),
	  settingsJson_(pluginConfigDir / "updater.json"),
	  installedDir_(configRoot / "updates" / "installed"),
	  attemptJson_(pluginConfigDir / "install-attempt.json"),
	  installLog_(configRoot / "updates" / "last-install.log"),
	  current_(current),
	  portable_(portable)
{
	settings_ = loadSettings(u8(settingsJson_));
	if (portable_) {
		blog(LOG_INFO, "[certifried-bridge] portable copy: updates are checked and shown, never installed by Setup");
	}
	// Task 3.4: installed for all users (Program Files, or Inno's uninstall entry in HKLM names this folder)?
	allUsers_ = isAllUsersInstall(appDirectory(),
				      {knownFolder(FOLDERID_ProgramFiles), knownFolder(FOLDERID_ProgramFilesX86)},
				      hklmInstallLocation());
	if (allUsers_) {
		blog(LOG_INFO,
		     "[certifried-bridge] installed for all users: updates ask Windows for administrator rights");
	}
	network_ = new QNetworkAccessManager(this);
	timer_.setInterval(kDueCheckTimerMs);
	connect(&timer_, &QTimer::timeout, this, &Updater::checkIfDue);
	status_ = QStringLiteral("Version %1 (%2 channel)")
			  .arg(qversion(current_), QString::fromLatin1(channelName(settings_.channel)));
}

Updater::~Updater()
{
	cancelInFlight();
	// Worker threads run code from this DLL; they must finish before the module can unload.
	waitForHashing();
}

QString Updater::releasesPageUrl()
{
	return QStringLiteral("https://github.com/" CF_UPDATE_REPO "/releases");
}

void Updater::start()
{
	reportLastInstall();
	if (updateAction(portable_) == UpdateAction::NotifyOnly) {
		discardPending(); // a download from before this rule is never installed from a portable copy
	} else {
		cleanupStalePending();
	}
	checkIfDue();
	timer_.start();
}

QString Updater::takeStartupNotice()
{
	QString notice;
	notice.swap(startupNotice_);
	return notice;
}

// R29: the installer runs detached after the app has gone, so its result is read here, at the next
// start. A failed update is not retried on the next exit (that would rerun it at every close); the
// next scheduled check downloads it again. Nothing is reported or discarded until the Setup log shows
// that Setup ended (fix round M5): a manual start while a silent install is still running must not
// throw away a good download or report a failure that did not happen.
void Updater::reportLastInstall()
{
	std::error_code ec;
	const auto attempt = loadInstallAttempt(u8(attemptJson_));
	if (!attempt || !attemptIsFresh(*attempt, QDateTime::currentSecsSinceEpoch())) {
		fs::remove(attemptJson_, ec); // missing, malformed or stale (fix round M1)
		return;
	}

	const QString to = qversion(attempt->to);
	switch (attemptOutcome(*attempt, current_)) {
	case AttemptOutcome::Unrelated:
		fs::remove(attemptJson_, ec);
		return;
	case AttemptOutcome::Installed:
		fs::remove(attemptJson_, ec);
		setStatus(attempt->rollback ? QStringLiteral("Rolled back to %1.").arg(to)
					    : QStringLiteral("Updated to %1.").arg(to));
		return;
	case AttemptOutcome::NotInstalled:
		break;
	}

	const std::string logTail = readInstallLogTail();
	const InstallLogState logState = parseInstallLog(logTail);
	// Task 3.4: a per-machine Setup that ended without a log never got going: Windows asked for administrator rights
	// and the answer was no (or Setup could not start). Said once; this version is then not downloaded again by the
	// automatic checks, so Windows does not ask at every exit. "Check now" tries again.
	if (adminPromptDeclined(*attempt, logState, setupStillRunning(*attempt), installLogProgressed(logTail))) {
		fs::remove(attemptJson_, ec);
		QString message;
		if (attempt->rollback) {
			message = QStringLiteral(
					  "The rollback to %1 did not run: Windows asked for administrator permission "
					  "and it was not given, or Setup stopped before it began. You are still on "
					  "%2.")
					  .arg(to, qversion(current_));
		} else {
			discardPending();
			settings_.declined = attempt->to;
			saveSettings();
			message = QStringLiteral(
					  "The update to %1 was not installed: CertiFried Studio is installed for all "
					  "users, so Windows asked for administrator permission, and it was not "
					  "given (or Setup stopped before it began). You are still on %2. It is not "
					  "tried again by itself; choose Check now in CertiFried updates to try "
					  "again.")
					  .arg(to, qversion(current_));
		}
		blog(LOG_WARNING,
		     "[certifried-bridge] %s %s did not start (administrator prompt declined or Setup "
		     "failed early); still on %s",
		     attempt->rollback ? "rollback to" : "update to", formatVersion(attempt->to).c_str(),
		     formatVersion(current_).c_str());
		startupNotice_ = message;
		setStatus(message);
		return;
	}
	if (logState == InstallLogState::NotFinished) {
		// Setup may still be running; keep the record (and the download) for the next start.
		blog(LOG_INFO, "[certifried-bridge] the installer for %s has not finished yet; nothing to report",
		     formatVersion(attempt->to).c_str());
		return;
	}
	fs::remove(attemptJson_, ec);

	const QString logPath = QDir::toNativeSeparators(qpath(installLog_));
	QString why;
	switch (logState) {
	case InstallLogState::BackupFailed:
		why = QStringLiteral("Setup could not back up your settings first, so it stopped without changing "
				     "anything.");
		break;
	case InstallLogState::Succeeded:
		why = QStringLiteral("Setup reported a finished install, but this is still the earlier version.");
		break;
	default:
		why = QStringLiteral("Setup did not finish.");
		break;
	}
	const QString what = attempt->rollback ? QStringLiteral("The rollback to %1 did not run.").arg(to)
					       : QStringLiteral("The update to %1 was not installed.").arg(to);

	QString message = QStringLiteral("%1 %2 You are still on %3. The Setup log is %4.")
				  .arg(what, why, qversion(current_), logPath);
	if (!attempt->rollback) {
		discardPending();
		message += QStringLiteral(" The next update check will try again.");
	}
	blog(LOG_WARNING, "[certifried-bridge] %s %s did not install; still on %s",
	     attempt->rollback ? "rollback to" : "update to", formatVersion(attempt->to).c_str(),
	     formatVersion(current_).c_str());
	startupNotice_ = message;
	setStatus(message);
}

// The last MB of the Setup log: the end markers are written last (fix round M6).
std::string Updater::readInstallLogTail() const
{
	constexpr qint64 kTailBytes = 1024 * 1024;
	QFile log(qpath(installLog_));
	if (!log.open(QIODevice::ReadOnly)) {
		return {};
	}
	const qint64 size = log.size();
	if (size > kTailBytes && !log.seek(size - kTailBytes)) {
		return {};
	}
	return log.readAll().toStdString();
}

void Updater::checkIfDue()
{
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	const qint64 last = settings_.lastCheck;
	// Never checked, 6 h passed, or the clock went backwards.
	if (last <= 0 || now - last >= kCheckIntervalSecs || last > now) {
		startCheck(/*manual=*/false);
	}
}

void Updater::saveSettings()
{
	if (!cf::saveSettings(u8(settingsJson_), settings_)) {
		blog(LOG_WARNING, "[certifried-bridge] could not save updater.json");
	}
}

void Updater::setStatus(const QString &status)
{
	status_ = status;
	blog(LOG_INFO, "[certifried-bridge] %s", status.toUtf8().constData());
	emit statusChanged(status_);
}

void Updater::verifyAsync(const std::string &path, const std::string &sha256, std::function<void(bool)> done,
			  std::function<void()> stale)
{
	const quint64 epoch = epoch_;
	++hashing_;
	auto *watcher = new QFutureWatcher<bool>(this);
	connect(watcher, &QFutureWatcher<bool>::finished, this,
		[this, watcher, epoch, done = std::move(done), stale = std::move(stale)]() {
			watcher->deleteLater();
			const bool ok = watcher->result();
			if (epoch != epoch_) {
				// Started before a channel switch or exit: the result no longer applies.
				if (stale) {
					stale();
				}
				return;
			}
			--hashing_;
			done(ok);
		});
	watcher->setFuture(hashInBackground(path, sha256));
}

void Updater::waitForHashing()
{
	for (QFutureWatcherBase *watcher : findChildren<QFutureWatcherBase *>(Qt::FindDirectChildrenOnly)) {
		watcher->disconnect(this);
		watcher->waitForFinished();
	}
}

void Updater::cancelInFlight()
{
	++epoch_;
	hashing_ = 0;

	// Detach first, so aborting does not run the finished handlers.
	if (checkReply_) {
		checkReply_->disconnect(this);
		checkReply_->abort();
		checkReply_->deleteLater();
		checkReply_.clear();
	}
	if (downloadReply_) {
		downloadReply_->disconnect(this);
		downloadReply_->abort();
		downloadReply_->deleteLater();
		downloadReply_.clear();
	}
	if (downloadFile_) {
		downloadFile_->remove(); // closes, then deletes the .part
		delete downloadFile_;
		downloadFile_ = nullptr;
	}
	downloading_.reset();
	downloadedBytes_ = 0;
}

void Updater::setChannel(Channel channel)
{
	if (channel == settings_.channel) {
		return;
	}
	settings_.channel = channel;
	saveSettings();
	blog(LOG_INFO, "[certifried-bridge] channel set to %s", channelName(channel));

	// Stop anything started under the old channel before touching pending files, so an
	// in-flight beta download cannot finish and be saved as pending on Stable.
	cancelInFlight();
	const auto pending = loadPending(u8(pendingJson_));
	if (pending && !pendingAllowed(pending->prerelease, channel)) {
		discardPending();
	}
	startCheck(/*manual=*/true);
}

// Task 4.3: whether the running version is published as stable (gates the Electron Studio offer). Kept in updater.json,
// so the offer does not depend on a check having run in this session; a version the list does not show keeps what was
// known.
void Updater::noteRunningRelease(const std::vector<ReleaseInfo> &releases)
{
	const std::optional<bool> stable = releasedAsStable(releases, current_);
	if (!stable) {
		return;
	}
	const std::optional<CfVersion> next = *stable ? std::optional<CfVersion>(current_) : std::nullopt;
	const bool changed = next.has_value() != settings_.stableVersion.has_value() ||
			     (next && compareVersions(*next, *settings_.stableVersion) != 0);
	if (changed) {
		settings_.stableVersion = next;
		saveSettings();
		blog(LOG_INFO, "[certifried-bridge] the running version %s is published as %s",
		     formatVersion(current_).c_str(), *stable ? "stable" : "a prerelease");
	}
}

bool Updater::runningIsStable() const
{
	return settings_.stableVersion && compareVersions(*settings_.stableVersion, current_) == 0;
}

void Updater::setElectronRetireAnswer(RetireAnswer answer)
{
	settings_.electronRetire = answer;
	saveSettings();
	blog(LOG_INFO, "[certifried-bridge] Electron CertiFried Studio: answered \"%s\"", retireAnswerName(answer));
}

void Updater::checkNow()
{
	// The person asked: a version whose administrator prompt was declined (Task 3.4) is offered again.
	if (settings_.declined) {
		settings_.declined.reset();
		saveSettings();
	}
	startCheck(/*manual=*/true);
}

void Updater::startCheck(bool manual)
{
	if (checkReply_ || downloadReply_ || hashing_ > 0) {
		return;
	}
	manualCheck_ = manual;

	setStatus(QStringLiteral("Checking for updates…"));

	const QUrl url(QStringLiteral("https://api.github.com/repos/" CF_UPDATE_REPO "/releases?per_page=20"));
	QNetworkRequest req = makeRequest(url, kApiTimeoutMs);
	req.setRawHeader("Accept", "application/vnd.github+json");
	req.setRawHeader("X-GitHub-Api-Version", "2022-11-28");

	QNetworkReply *reply = network_->get(req);
	checkReply_ = reply;
	guardRedirects(reply);
	connect(reply, &QNetworkReply::finished, this, [this, reply]() {
		reply->deleteLater();
		checkReply_.clear();
		handleReleases(reply);
	});
}

void Updater::handleReleases(QNetworkReply *reply)
{
	settings_.lastCheck = QDateTime::currentSecsSinceEpoch();
	saveSettings();

	if (reply->error() != QNetworkReply::NoError) {
		const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		setStatus(QStringLiteral("Update check failed (HTTP %1, network error %2).")
				  .arg(http)
				  .arg(static_cast<int>(reply->error())));
		return;
	}

	const QByteArray body = reply->read(kMaxReleasesJsonBytes + 1);
	if (body.size() > kMaxReleasesJsonBytes) {
		setStatus(QStringLiteral("Update check failed: the release list is too large."));
		return;
	}

	const auto releases = parseReleases(body.toStdString());
	noteRunningRelease(releases);
	auto update = pickUpdate(releases, current_, settings_.channel);

	// After a rollback, the version rolled back from (and anything older) is not offered again.
	if (update && settings_.skipThrough && compareVersions(update->version, *settings_.skipThrough) <= 0) {
		update.reset();
	}

	if (!update) {
		discardPending();
		setStatus(QStringLiteral("Up to date (%1, %2 channel).")
				  .arg(qversion(current_), QString::fromLatin1(channelName(settings_.channel))));
		return;
	}

	// Final review I3: a portable copy says so and links the portable zip; it never downloads Setup.
	if (updateAction(portable_) == UpdateAction::NotifyOnly) {
		discardPending();
		const QString text = QString::fromStdString(portableUpdateText(update->version, current_));
		setStatus(text);
		if (!manualCheck_ && notifyPortable(settings_, update->version)) {
			settings_.portableNotified = update->version;
			saveSettings();
			emit portableUpdateAvailable(text);
		}
		return;
	}

	// Task 3.4: its administrator prompt was declined; only "Check now" downloads it again.
	if (skipDeclined(settings_, update->version, manualCheck_)) {
		discardPending();
		setStatus(QStringLiteral("Update %1 is available. It was not installed because Windows' administrator "
					 "prompt was declined; choose Check now to try again.")
				  .arg(qversion(update->version)));
		return;
	}

	// Already downloaded? Re-hash it off the UI thread; download again if it changed.
	if (auto pending = loadPending(u8(pendingJson_))) {
		const fs::path exe = pendingDir_ / fs::u8path(installerAssetName(pending->version));
		if (compareVersions(pending->version, update->version) == 0 &&
		    pending->sha256 == update->installer->sha256 &&
		    pendingAllowed(pending->prerelease, settings_.channel)) {
			const ReleaseInfo release = *update;
			verifyAsync(u8(exe), pending->sha256, [this, release](bool ok) {
				if (ok) {
					setStatus(readyText(release.version));
				} else {
					download(release);
				}
			});
			return;
		}
	}

	download(*update);
}

void Updater::download(const ReleaseInfo &release)
{
	if (updateAction(portable_) != UpdateAction::Download) {
		return; // final review I3: never in a portable copy (handleReleases does not get here)
	}
	const QUrl url(QString::fromStdString(release.installer->url));
	const QUrl expectedPrefix(QStringLiteral("https://github.com/" CF_UPDATE_REPO "/releases/download/"));
	if (url.scheme() != QLatin1String("https") || url.host().toLower() != QLatin1String("github.com") ||
	    !url.toString().startsWith(expectedPrefix.toString(), Qt::CaseInsensitive)) {
		blog(LOG_WARNING, "[certifried-bridge] update rejected: unexpected download URL");
		setStatus(QStringLiteral("Update rejected: the download is not from this app's GitHub releases."));
		return;
	}

	discardPending();

	std::error_code ec;
	fs::create_directories(pendingDir_, ec);
	// Unique per epoch, so a stale download being hashed never shares a file with a new one.
	const fs::path partPath =
		pendingDir_ / fs::u8path(release.installer->name + "." + std::to_string(epoch_) + ".part");

	downloadFile_ = new QFile(qpath(partPath));
	if (!downloadFile_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		delete downloadFile_;
		downloadFile_ = nullptr;
		setStatus(QStringLiteral("Update download failed: cannot write to the update folder."));
		return;
	}

	downloading_ = release;
	downloadedBytes_ = 0;
	setStatus(QStringLiteral("Downloading update %1…").arg(qversion(release.version)));

	QNetworkReply *reply = network_->get(makeRequest(url, kDownloadStallTimeoutMs));
	downloadReply_ = reply;
	guardRedirects(reply);
	connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
		if (!downloadFile_) {
			return;
		}
		const QByteArray chunk = reply->readAll();
		downloadedBytes_ += chunk.size();
		if (downloadedBytes_ > kMaxInstallerBytes || downloadFile_->write(chunk) != chunk.size()) {
			reply->abort();
		}
	});
	connect(reply, &QNetworkReply::finished, this, [this, reply]() {
		reply->deleteLater();
		downloadReply_.clear();
		finishDownload(reply);
	});
}

void Updater::finishDownload(QNetworkReply *reply)
{
	if (!downloadFile_ || !downloading_) {
		return;
	}

	if (reply->error() == QNetworkReply::NoError && downloadedBytes_ <= kMaxInstallerBytes) {
		const QByteArray rest = reply->readAll();
		downloadedBytes_ += rest.size();
		if (downloadFile_->write(rest) != rest.size()) {
			downloadedBytes_ = kMaxInstallerBytes + 1;
		}
	}

	const QString partPath = downloadFile_->fileName();
	downloadFile_->close();
	delete downloadFile_;
	downloadFile_ = nullptr;
	const ReleaseInfo release = *downloading_;
	downloading_.reset();

	if (reply->error() != QNetworkReply::NoError || downloadedBytes_ > kMaxInstallerBytes) {
		QFile::remove(partPath);
		setStatus(QStringLiteral("Update download failed (network error %1); will retry later.")
				  .arg(static_cast<int>(reply->error())));
		return;
	}

	setStatus(QStringLiteral("Verifying update %1…").arg(qversion(release.version)));
	verifyAsync(
		partPath.toStdString(), release.installer->sha256,
		[this, release, partPath](bool ok) { finalizeDownload(release, partPath, ok); },
		[partPath]() { QFile::remove(partPath); });
}

void Updater::finalizeDownload(const ReleaseInfo &release, const QString &partPath, bool hashOk)
{
	// Review Focus 1: a tampered or truncated download is deleted, never installed.
	if (!hashOk) {
		QFile::remove(partPath);
		blog(LOG_WARNING, "[certifried-bridge] update rejected: hash mismatch");
		setStatus(QStringLiteral("Update %1 rejected: the download did not match its published checksum.")
				  .arg(qversion(release.version)));
		return;
	}

	if (!pendingAllowed(release.prerelease, settings_.channel)) {
		QFile::remove(partPath);
		blog(LOG_WARNING, "[certifried-bridge] update discarded: %s is a prerelease and the channel is stable",
		     formatVersion(release.version).c_str());
		setStatus(QStringLiteral("Up to date (%1, %2 channel).")
				  .arg(qversion(current_), QString::fromLatin1(channelName(settings_.channel))));
		return;
	}

	const QString finalPath = qpath(pendingDir_ / fs::u8path(release.installer->name));
	QFile::remove(finalPath);
	if (!QFile::rename(partPath, finalPath) ||
	    !savePending(u8(pendingJson_),
			 PendingUpdate{release.version, release.installer->sha256, release.prerelease})) {
		QFile::remove(partPath);
		QFile::remove(finalPath);
		setStatus(QStringLiteral("Update download failed: cannot save it in the update folder."));
		return;
	}

	setStatus(readyText(release.version));
}

QString Updater::readyText(const CfVersion &version) const
{
	QString text =
		QStringLiteral("Update %1 is ready. It installs %2, and the app restarts.")
			.arg(qversion(version), QString::fromStdString(whenItQuits(closeHidesToTrayNow(), "the app")));
	if (allUsers_) {
		// Task 3.4: said before it happens, so the prompt at exit is no surprise.
		text += QStringLiteral(" CertiFried Studio is installed for all users, so Windows will ask for "
				       "administrator permission then.");
	}
	return text;
}

CfVersion Updater::rollbackMinimum() const
{
	return allUsers_ ? kMinAllUsersVersion : kMinRollbackVersion;
}

void Updater::discardPending()
{
	std::error_code ec;
	fs::remove(pendingJson_, ec);
	if (!fs::exists(pendingDir_, ec)) {
		return;
	}
	for (fs::directory_iterator it(pendingDir_, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
		std::error_code removeEc;
		fs::remove(it->path(), removeEc);
	}
}

void Updater::cleanupStalePending()
{
	const auto pending = loadPending(u8(pendingJson_));
	if (!pending || compareVersions(pending->version, current_) <= 0 ||
	    !pendingAllowed(pending->prerelease, settings_.channel)) {
		discardPending();
	}
}

std::optional<CfVersion> Updater::rollbackVersion() const
{
	if (!rollbackAllowed(portable_)) {
		return std::nullopt;
	}
	return rollbackTarget(recordedInstalledVersions(u8(installedDir_)), current_, rollbackMinimum());
}

bool Updater::rollbackOnlyBelowMinimum() const
{
	if (!rollbackAllowed(portable_)) {
		return false;
	}
	const auto recorded = recordedInstalledVersions(u8(installedDir_));
	return !rollbackTarget(recorded, current_, rollbackMinimum()) && rollbackTarget(recorded, current_);
}

void Updater::requestRollback()
{
	if (!rollbackAllowed(portable_)) {
		setStatus(QStringLiteral("A portable copy does not roll back: unzip the earlier portable zip into a new folder "
					 "and copy your config folder across."));
		return;
	}
	const auto target = rollbackVersion();
	if (!target) {
		setStatus(rollbackOnlyBelowMinimum()
				  ? QStringLiteral("Can't roll back below %1: earlier installers can't back up your "
						   "settings safely.")
					    .arg(qversion(rollbackMinimum()))
				  : QStringLiteral("No verified earlier version to roll back to."));
		return;
	}

	const std::string sha256 = installedRecordFor(u8(installedDir_), *target);
	const fs::path exe = installedDir_ / fs::u8path(formatVersion(*target) + ".exe");
	setStatus(QStringLiteral("Checking the installer for %1…").arg(qversion(*target)));

	const CfVersion version = *target;
	verifyAsync(u8(exe), sha256, [this, version](bool ok) {
		if (!ok) {
			blog(LOG_WARNING,
			     "[certifried-bridge] rollback refused: installer for %s does not match its record",
			     formatVersion(version).c_str());
			setStatus(QStringLiteral(
					  "Rollback to %1 refused: its installer does not match the recorded checksum.")
					  .arg(qversion(version)));
			return;
		}

		rollbackTo_ = version;
		if (!settings_.skipThrough || compareVersions(current_, *settings_.skipThrough) > 0) {
			settings_.skipThrough = current_;
		}
		saveSettings();
		discardPending();
		setStatus(QStringLiteral("Rollback to %1 runs %2, and the app restarts.")
				  .arg(qversion(version),
				       QString::fromStdString(whenItQuits(closeHidesToTrayNow(), "the app"))));
	});
}

bool Updater::launchInstaller(const fs::path &exe, const CfVersion &target, bool rollback)
{
	// Task 3.4: an all-users install never runs an installer that cannot install for all users (it would add a
	// second, per-user copy).
	if (!installerFitsInstall(target, allUsers_)) {
		blog(LOG_WARNING,
		     "[certifried-bridge] not starting the installer for %s: it cannot install for all users",
		     formatVersion(target).c_str());
		return false;
	}
	std::error_code ec;
	fs::create_directories(installLog_.parent_path(), ec);
	// An old log must never be read as this run's result.
	fs::remove(installLog_, ec);
	InstallAttempt attempt{current_, target, rollback, QDateTime::currentSecsSinceEpoch()};
	attempt.allUsers = allUsers_;
	if (!saveInstallAttempt(u8(attemptJson_), attempt)) {
		blog(LOG_WARNING, "[certifried-bridge] could not save install-attempt.json");
	}

	QStringList args;
	for (const std::string &a :
	     installerArguments(allUsers_, QDir::toNativeSeparators(qpath(installLog_)).toUtf8().toStdString())) {
		args << QString::fromUtf8(a.c_str());
	}

	// Started as this user, never elevated by us: for an all-users install Setup asks Windows for administrator
	// rights itself and keeps this unelevated process to start the app again as this user (ExecAsOriginalUser).
	qint64 pid = 0;
	// No handles inherited (Task 3.5): Setup holding obs-websocket's sockets kept this app from exiting while Setup
	// waited for it to exit.
	const bool ok = startDetachedNoInherit(qpath(exe), args, qpath(exe.parent_path()), &pid);
	if (!ok) {
		fs::remove(attemptJson_, ec);
	}
	if (ok) {
		// Setup's identity, so the next start can tell "still running" from "ended without a log" (declined).
		attempt.setupPid = static_cast<std::uint32_t>(pid);
		attempt.setupCreated = processCreated(static_cast<DWORD>(pid));
		saveInstallAttempt(u8(attemptJson_), attempt);
		blog(LOG_INFO, "[certifried-bridge] started installer %s (pid %lld)%s", u8(exe.filename()).c_str(),
		     static_cast<long long>(pid),
		     allUsers_ ? " for all users; Windows asks for administrator rights" : "");
	} else {
		blog(LOG_WARNING, "[certifried-bridge] could not start installer %s", u8(exe.filename()).c_str());
	}
	return ok;
}

bool Updater::installQueued() const
{
	if (exitInstall(portable_, false, true, true) == ExitInstall::None) {
		return false; // final review I3: a portable copy starts no installer
	}
	if (rollbackTo_) {
		return true;
	}
	const auto pending = loadPending(u8(pendingJson_));
	return pending && compareVersions(pending->version, current_) > 0 &&
	       pendingAllowed(pending->prerelease, settings_.channel);
}

void Updater::onExit()
{
	timer_.stop();
	cancelInFlight();
	waitForHashing();

	// Leftover downloads (aborted, or stale results that were never delivered) are never valid.
	std::error_code ec;
	for (fs::directory_iterator it(pendingDir_, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
		if (it->path().extension() == ".part") {
			std::error_code removeEc;
			fs::remove(it->path(), removeEc);
		}
	}

	const auto pending = loadPending(u8(pendingJson_));
	const bool pendingNewer = pending && compareVersions(pending->version, current_) > 0;
	switch (exitInstall(portable_, handoff_, rollbackTo_.has_value(), pendingNewer)) {
	case ExitInstall::None:
		if (portable_ && (rollbackTo_ || pendingNewer)) {
			blog(LOG_INFO, "[certifried-bridge] portable copy: no installer started at this exit");
		} else if (handoff_ && (rollbackTo_ || pendingNewer)) {
			// Review I1: Restart elevated is handing over to a new elevated copy right now; an installer started now would
			// wait for that copy, close it and start the app unelevated. The update stays queued for a later exit (a rollback
			// request is per session and must be asked for again).
			blog(LOG_INFO,
			     "[certifried-bridge] Restart elevated: no installer started at this exit; the %s waits",
			     rollbackTo_ ? "rollback" : "update");
		}
		return;
	case ExitInstall::Rollback:
		break;
	case ExitInstall::Update:
		break;
	}

	if (rollbackTo_) {
		const fs::path exe = installedDir_ / fs::u8path(formatVersion(*rollbackTo_) + ".exe");
		const std::string sha256 = installedRecordFor(u8(installedDir_), *rollbackTo_);
		if (sha256.empty() || !verifyFileSha256(u8(exe), sha256)) {
			blog(LOG_WARNING,
			     "[certifried-bridge] rollback refused: installer for %s is missing or does not match its record",
			     formatVersion(*rollbackTo_).c_str());
			return;
		}
		launchInstaller(exe, *rollbackTo_, /*rollback=*/true);
		return;
	}

	if (!pendingNewer) {
		return;
	}

	if (!pendingAllowed(pending->prerelease, settings_.channel)) {
		blog(LOG_WARNING, "[certifried-bridge] update discarded: %s is a prerelease and the channel is stable",
		     formatVersion(pending->version).c_str());
		discardPending();
		return;
	}

	const fs::path exe = pendingDir_ / fs::u8path(installerAssetName(pending->version));
	if (!verifyFileSha256(u8(exe), pending->sha256)) {
		blog(LOG_WARNING, "[certifried-bridge] update rejected: hash mismatch");
		discardPending();
		return;
	}

	launchInstaller(exe, pending->version, /*rollback=*/false);
}

} // namespace cf
