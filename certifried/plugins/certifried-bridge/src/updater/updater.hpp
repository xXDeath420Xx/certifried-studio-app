#pragma once

// GitHub Releases updater: checks, downloads in the background, verifies the SHA-256 digest
// GitHub publishes for the asset, and runs the installer when the app closes.
//
// Network: only https://api.github.com/repos/<CF_UPDATE_REPO>/releases and the installer asset
// URL GitHub returns (https://github.com/...; GitHub redirects the download to
// *.githubusercontent.com). No credentials or auth headers are ever sent.

#include "releases.hpp"
#include "update-store.hpp"
#include "version.hpp"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <filesystem>
#include <optional>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;

namespace cf {

class Updater : public QObject {
	Q_OBJECT

public:
	// pluginConfigDir: <root>/plugin_config/certifried-bridge, configRoot: <root>.
	Updater(const std::filesystem::path &pluginConfigDir, const std::filesystem::path &configRoot,
		const CfVersion &current, QObject *parent = nullptr);
	~Updater() override;

	// Removes stale pending files, checks if a check is due (never checked, or 6 h since the
	// last one), and then re-checks every 6 h while the app runs.
	void start();
	// User-triggered check, regardless of when the last one ran.
	void checkNow();

	Channel channel() const { return settings_.channel; }
	void setChannel(Channel channel);

	const CfVersion &currentVersion() const { return current_; }
	std::optional<CfVersion> rollbackVersion() const;
	bool rollbackRequested() const { return rollbackTo_.has_value(); }
	// Runs installed/<v>.exe when the app closes, and stops offering versions up to the
	// current one, so the next check does not reinstall what the user rolled back from.
	bool requestRollback();

	QString status() const { return status_; }
	static QString releasesPageUrl();

	// Called on OBS_FRONTEND_EVENT_EXIT: launches the rollback or the verified pending installer.
	void onExit();

signals:
	void statusChanged(const QString &status);

private:
	void checkIfDue();
	void handleReleases(QNetworkReply *reply);
	void download(const ReleaseInfo &release);
	void finishDownload(QNetworkReply *reply);
	void discardPending();
	void cleanupStalePending();
	void setStatus(const QString &status);
	bool launchInstaller(const std::filesystem::path &exe);
	void saveSettings();

	std::filesystem::path pluginDir_;
	std::filesystem::path pendingDir_;
	std::filesystem::path pendingJson_;
	std::filesystem::path settingsJson_;
	std::filesystem::path installedDir_;
	CfVersion current_;
	UpdaterSettings settings_;
	std::optional<CfVersion> rollbackTo_;

	QNetworkAccessManager *network_ = nullptr;
	QPointer<QNetworkReply> checkReply_;
	QPointer<QNetworkReply> downloadReply_;
	QFile *downloadFile_ = nullptr;
	std::optional<ReleaseInfo> downloading_;
	qint64 downloadedBytes_ = 0;
	QTimer timer_;
	QString status_;
};

} // namespace cf
