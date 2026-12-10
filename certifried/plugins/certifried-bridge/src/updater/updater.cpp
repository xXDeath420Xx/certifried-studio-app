#include "updater.hpp"

#include <obs-module.h>

#include <QDateTime>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QUrl>

#ifndef CF_UPDATE_REPO
#error "CF_UPDATE_REPO must be defined by CMake (<owner>/<repo>)"
#endif

namespace cf {

namespace fs = std::filesystem;

namespace {

constexpr qint64 kCheckIntervalSecs = 6 * 60 * 60;
constexpr int kDueCheckTimerMs = 30 * 60 * 1000; // re-evaluates "6 h since the last check"
constexpr int kApiTimeoutMs = 60 * 1000;
constexpr int kDownloadStallTimeoutMs = 5 * 60 * 1000;
constexpr qint64 kMaxReleasesJsonBytes = 8 * 1024 * 1024;
constexpr qint64 kMaxInstallerBytes = 1024LL * 1024 * 1024;

const QStringList kInstallerArgs = {"/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"};

QString qpath(const fs::path &p)
{
	return QString::fromStdWString(p.wstring());
}

std::string u8(const fs::path &p)
{
	return p.u8string();
}

// Only GitHub over https: api.github.com for the release list, github.com for the asset URL the
// API returns, and GitHub's own download hosts it redirects to.
bool isAllowedHost(const QUrl &url)
{
	if (url.scheme() != QLatin1String("https")) {
		return false;
	}
	const QString host = url.host().toLower();
	return host == QLatin1String("api.github.com") || host == QLatin1String("github.com") ||
	       host.endsWith(QLatin1String(".githubusercontent.com"));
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

} // namespace

Updater::Updater(const fs::path &pluginConfigDir, const fs::path &configRoot, const CfVersion &current, QObject *parent)
	: QObject(parent),
	  pluginDir_(pluginConfigDir),
	  pendingDir_(pluginConfigDir / "pending"),
	  pendingJson_(pluginConfigDir / "pending.json"),
	  settingsJson_(pluginConfigDir / "updater.json"),
	  installedDir_(configRoot / "updates" / "installed"),
	  current_(current)
{
	settings_ = loadSettings(u8(settingsJson_));
	network_ = new QNetworkAccessManager(this);
	timer_.setInterval(kDueCheckTimerMs);
	connect(&timer_, &QTimer::timeout, this, &Updater::checkIfDue);
	status_ = QStringLiteral("Version %1 (%2 channel)")
			  .arg(QString::fromStdString(formatVersion(current_)),
			       QString::fromLatin1(channelName(settings_.channel)));
}

Updater::~Updater()
{
	// Detach first, so aborting does not run the finished handlers on a half-destroyed object.
	if (downloadReply_) {
		downloadReply_->disconnect(this);
		downloadReply_->abort();
	}
	if (checkReply_) {
		checkReply_->disconnect(this);
		checkReply_->abort();
	}
	if (downloadFile_) {
		downloadFile_->remove();
		delete downloadFile_;
		downloadFile_ = nullptr;
	}
}

QString Updater::releasesPageUrl()
{
	return QStringLiteral("https://github.com/" CF_UPDATE_REPO "/releases");
}

void Updater::start()
{
	cleanupStalePending();
	checkIfDue();
	timer_.start();
}

void Updater::checkIfDue()
{
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	const qint64 last = settings_.lastCheck;
	// Never checked, 6 h passed, or the clock went backwards.
	if (last <= 0 || now - last >= kCheckIntervalSecs || last > now) {
		checkNow();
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

void Updater::setChannel(Channel channel)
{
	if (channel == settings_.channel) {
		return;
	}
	settings_.channel = channel;
	saveSettings();
	blog(LOG_INFO, "[certifried-bridge] channel set to %s", channelName(channel));

	// A beta that was downloaded for the beta channel must not install on stable.
	if (channel == Channel::Stable) {
		discardPending();
	}
	checkNow();
}

void Updater::checkNow()
{
	if (checkReply_ || downloadReply_) {
		return;
	}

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
	auto update = pickUpdate(releases, current_, settings_.channel);

	// After a rollback, the version rolled back from (and anything older) is not offered again.
	if (update && settings_.skipThrough && compareVersions(update->version, *settings_.skipThrough) <= 0) {
		update.reset();
	}

	if (!update) {
		discardPending();
		setStatus(QStringLiteral("Up to date (%1, %2 channel).")
				  .arg(QString::fromStdString(formatVersion(current_)),
				       QString::fromLatin1(channelName(settings_.channel))));
		return;
	}

	// Already downloaded and still intact: nothing to do.
	if (auto pending = loadPending(u8(pendingJson_))) {
		const fs::path exe = pendingDir_ / fs::u8path(installerAssetName(pending->version));
		if (compareVersions(pending->version, update->version) == 0 &&
		    pending->sha256 == update->installer->sha256 && verifyFileSha256(u8(exe), pending->sha256)) {
			setStatus(QStringLiteral("Update %1 is ready and installs when you close the app.")
					  .arg(QString::fromStdString(formatVersion(update->version))));
			return;
		}
	}

	download(*update);
}

void Updater::download(const ReleaseInfo &release)
{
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
	const fs::path partPath = pendingDir_ / fs::u8path(release.installer->name + ".part");

	downloadFile_ = new QFile(qpath(partPath));
	if (!downloadFile_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		delete downloadFile_;
		downloadFile_ = nullptr;
		setStatus(QStringLiteral("Update download failed: cannot write to the update folder."));
		return;
	}

	downloading_ = release;
	downloadedBytes_ = 0;
	setStatus(QStringLiteral("Downloading update %1…").arg(QString::fromStdString(formatVersion(release.version))));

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

	// Review Focus 1: a tampered or truncated download is deleted, never installed.
	if (!verifyFileSha256(partPath.toStdString(), release.installer->sha256)) {
		QFile::remove(partPath);
		blog(LOG_WARNING, "[certifried-bridge] update rejected: hash mismatch");
		setStatus(QStringLiteral("Update %1 rejected: the download did not match its published checksum.")
				  .arg(QString::fromStdString(formatVersion(release.version))));
		return;
	}

	const QString finalPath = qpath(pendingDir_ / fs::u8path(release.installer->name));
	QFile::remove(finalPath);
	if (!QFile::rename(partPath, finalPath) ||
	    !savePending(u8(pendingJson_), PendingUpdate{release.version, release.installer->sha256})) {
		QFile::remove(partPath);
		QFile::remove(finalPath);
		setStatus(QStringLiteral("Update download failed: cannot save it in the update folder."));
		return;
	}

	setStatus(QStringLiteral("Update %1 is ready and installs when you close the app.")
			  .arg(QString::fromStdString(formatVersion(release.version))));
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
	auto pending = loadPending(u8(pendingJson_));
	if (!pending || compareVersions(pending->version, current_) <= 0) {
		discardPending();
	}
}

std::optional<CfVersion> Updater::rollbackVersion() const
{
	return rollbackTarget(listInstalledVersions(u8(installedDir_)), current_);
}

bool Updater::requestRollback()
{
	const auto target = rollbackVersion();
	if (!target) {
		return false;
	}

	rollbackTo_ = target;
	if (!settings_.skipThrough || compareVersions(current_, *settings_.skipThrough) > 0) {
		settings_.skipThrough = current_;
	}
	saveSettings();
	discardPending();

	setStatus(QStringLiteral("Rollback to %1 runs when you close the app.")
			  .arg(QString::fromStdString(formatVersion(*target))));
	return true;
}

bool Updater::launchInstaller(const fs::path &exe)
{
	qint64 pid = 0;
	const bool ok = QProcess::startDetached(qpath(exe), kInstallerArgs, qpath(exe.parent_path()), &pid);
	if (ok) {
		blog(LOG_INFO, "[certifried-bridge] started installer %s (pid %lld)", u8(exe.filename()).c_str(),
		     static_cast<long long>(pid));
	} else {
		blog(LOG_WARNING, "[certifried-bridge] could not start installer %s", u8(exe.filename()).c_str());
	}
	return ok;
}

void Updater::onExit()
{
	timer_.stop();
	if (downloadReply_) {
		downloadReply_->abort();
	}

	if (rollbackTo_) {
		const fs::path exe = installedDir_ / fs::u8path(formatVersion(*rollbackTo_) + ".exe");
		std::error_code ec;
		if (fs::is_regular_file(exe, ec)) {
			launchInstaller(exe);
		} else {
			blog(LOG_WARNING, "[certifried-bridge] rollback installer for %s is missing",
			     formatVersion(*rollbackTo_).c_str());
		}
		return;
	}

	const auto pending = loadPending(u8(pendingJson_));
	if (!pending || compareVersions(pending->version, current_) <= 0) {
		return;
	}

	const fs::path exe = pendingDir_ / fs::u8path(installerAssetName(pending->version));
	if (!verifyFileSha256(u8(exe), pending->sha256)) {
		blog(LOG_WARNING, "[certifried-bridge] update rejected: hash mismatch");
		discardPending();
		return;
	}

	launchInstaller(exe);
}

} // namespace cf
