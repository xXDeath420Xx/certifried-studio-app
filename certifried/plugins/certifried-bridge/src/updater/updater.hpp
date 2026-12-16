#pragma once

// GitHub Releases updater: checks, downloads in the background, verifies the SHA-256 digest
// GitHub publishes for the asset, and runs the installer when the app closes.
//
// Network: only https://api.github.com/repos/<CF_UPDATE_REPO>/releases and the installer asset
// URL GitHub returns (https://github.com/<repo>/releases/download/...), which GitHub redirects
// to objects.githubusercontent.com or release-assets.githubusercontent.com. No credentials or
// auth headers are ever sent.
//
// Hashing on the check and download paths runs on a worker thread. Each async step carries the
// "epoch" it started in; a channel switch, exit or teardown bumps the epoch, so late results
// are dropped instead of acting on a state that no longer exists.

#include "releases.hpp"
#include "retire-rules.hpp"
#include "update-store.hpp"
#include "version.hpp"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;

namespace cf {

// True when closing the main window only hides it to the tray (the user config's BasicWindow/CfCloseToTray and
// SysTrayEnabled, quit-words.hpp): an update or rollback then runs when the app is quit, not when the window closes.
// Qt thread.
bool closeHidesToTrayNow();

class Updater : public QObject {
	Q_OBJECT

public:
	// pluginConfigDir: <root>/plugin_config/certifried-bridge, configRoot: <root>. portable (final review I3): a portable
	// copy checks and tells the person about a newer version, but never downloads or runs Setup and offers no rollback
	// (update-store.hpp updateAction, exitInstall, rollbackAllowed).
	Updater(const std::filesystem::path &pluginConfigDir, const std::filesystem::path &configRoot,
		const CfVersion &current, bool portable, QObject *parent = nullptr);
	~Updater() override;

	// Removes stale pending files, checks if a check is due (never checked, or 6 h since the
	// last one), and then re-checks every 6 h while the app runs.
	void start();
	// User-triggered check, regardless of when the last one ran.
	void checkNow();

	Channel channel() const { return settings_.channel; }
	void setChannel(Channel channel);

	const CfVersion &currentVersion() const { return current_; }
	// Highest installed version below the current one that has an installed.json record (R23).
	// Never below kMinRollbackVersion (older installers can't back up safely).
	std::optional<CfVersion> rollbackVersion() const;
	// True when the only earlier installers kept are below kMinRollbackVersion.
	bool rollbackOnlyBelowMinimum() const;
	bool rollbackRequested() const { return rollbackTo_.has_value(); }
	// Verifies installed/<v>.exe against its installed.json record (off the UI thread); if it
	// matches, the rollback runs when the app closes and versions up to the current one are not
	// offered again. The outcome is reported through statusChanged.
	void requestRollback();

	QString status() const { return status_; }
	static QString releasesPageUrl();

	// Task 4.3 (retire-rules.hpp): the running version was listed as a stable release (not a prerelease) by a check,
	// and the person's answer to "Remove CertiFried Studio for your own OBS?" (saved at once).
	bool runningIsStable() const;
	RetireAnswer electronRetireAnswer() const { return settings_.electronRetire; }
	void setElectronRetireAnswer(RetireAnswer answer);

	// Task 3.4: installed for all users (Program Files): updates ask Windows for administrator rights at exit, and
	// rollback never goes below kMinAllUsersVersion.
	bool allUsersInstall() const { return allUsers_; }
	bool portable() const { return portable_; }
	CfVersion rollbackMinimum() const;

	// Fix round 1 (review I1): an update or rollback would start at this close (the guard keeps Restart elevated off
	// meanwhile), and the guard's word that this close is a Restart elevated hand-off: onExit() then starts no installer
	// (exitInstall()), and a pending update stays for a later exit. Qt thread.
	bool installQueued() const;
	void setRestartHandoff() { handoff_ = true; }

	// After start(): a message for the user when the update or rollback started at the last exit
	// did not install (R29), otherwise empty. Returned once.
	QString takeStartupNotice();

	// Called on OBS_FRONTEND_EVENT_EXIT: launches the verified rollback or pending installer.
	// Synchronous on purpose: the app is closing. The installer restarts the app when it is done
	// (/RELAUNCH=1, never elevated) and logs to <root>/updates/last-install.log.
	void onExit();

signals:
	void statusChanged(const QString &status);
	// Final review I3: an automatic check of a portable copy found a newer version (once per version).
	void portableUpdateAvailable(const QString &text);

private:
	void checkIfDue();
	void startCheck(bool manual);
	QString readyText(const CfVersion &version) const;
	void handleReleases(QNetworkReply *reply);
	void noteRunningRelease(const std::vector<ReleaseInfo> &releases);
	void download(const ReleaseInfo &release);
	void finishDownload(QNetworkReply *reply);
	void finalizeDownload(const ReleaseInfo &release, const QString &partPath, bool hashOk);
	void cancelInFlight();
	void discardPending();
	void cleanupStalePending();
	void setStatus(const QString &status);
	void reportLastInstall();
	std::string readInstallLogTail() const;
	bool launchInstaller(const std::filesystem::path &exe, const CfVersion &target, bool rollback);
	void saveSettings();
	void waitForHashing();
	// Hashes on a worker thread; done(ok) runs on this thread only if the epoch is unchanged,
	// otherwise stale(), if given, runs instead.
	void verifyAsync(const std::string &path, const std::string &sha256, std::function<void(bool)> done,
			 std::function<void()> stale = {});

	std::filesystem::path pluginDir_;
	std::filesystem::path pendingDir_;
	std::filesystem::path pendingJson_;
	std::filesystem::path settingsJson_;
	std::filesystem::path installedDir_;
	std::filesystem::path attemptJson_;
	std::filesystem::path installLog_;
	CfVersion current_;
	QString startupNotice_;
	UpdaterSettings settings_;
	std::optional<CfVersion> rollbackTo_;
	bool allUsers_ = false;
	bool portable_ = false;
	bool manualCheck_ = false;
	bool handoff_ = false;

	QNetworkAccessManager *network_ = nullptr;
	QPointer<QNetworkReply> checkReply_;
	QPointer<QNetworkReply> downloadReply_;
	QFile *downloadFile_ = nullptr;
	std::optional<ReleaseInfo> downloading_;
	qint64 downloadedBytes_ = 0;
	int hashing_ = 0; // hashes in flight for the current epoch
	quint64 epoch_ = 0;
	QTimer timer_;
	QString status_;
};

} // namespace cf
