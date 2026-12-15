#pragma once

// Pending/installed bookkeeping for the updater. Pure logic, no libobs.
//
// Layout (config root = %APPDATA%\certifried-studio-app, or the portable config folder):
//   <root>/plugin_config/certifried-bridge/updater.json      {channel, lastCheck[, skipThrough, declined,
//                                                              stableVersion, electronRetire]}
//   <root>/plugin_config/certifried-bridge/pending/CertiFried-Studio-<v>-Setup.exe
//   <root>/plugin_config/certifried-bridge/pending.json      {version, sha256, prerelease}
//   <root>/updates/installed/<v>.exe                          written by the installer (Task 8)
//   <root>/updates/installed/installed.json                   {"<v>": "<sha256>"}, written by the installer (R23)
//   <root>/plugin_config/certifried-bridge/install-attempt.json  {from, to, kind}, see InstallAttempt (R29)
//   <root>/updates/last-install.log                           Setup log of the last update or rollback (R29)
//
// Paths are UTF-8 std::strings.

#include "releases.hpp"
#include "retire-rules.hpp"
#include "version.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace cf {

// The first version whose installer is safe to roll back to (R29 fix round, I1): it backs up long paths
// without browser caches, stops instead of installing without a backup, and restarts the app on
// /RELAUNCH=1. Kept installers of older versions are never offered for rollback.
inline constexpr CfVersion kMinRollbackVersion{33, 0, 3, 37};

// The highest installed version below current, and not below minimum when one is given.
std::optional<CfVersion> rollbackTarget(const std::vector<CfVersion> &installed, const CfVersion &current,
					const std::optional<CfVersion> &minimum = std::nullopt);

// True only if the file exists, can be read completely, and its SHA-256 equals expectedHex
// (64 hex digits, case-insensitive). Anything else, including an empty or malformed
// expectedHex, is false.
bool verifyFileSha256(const std::string &path, const std::string &expectedHex);

const char *channelName(Channel c); // "stable" | "beta"

struct UpdaterSettings {
	Channel channel = Channel::Stable;
	std::int64_t lastCheck = 0; // unix seconds, 0 = never
	// Set by a rollback: releases up to and including this version are not offered again,
	// so the next check does not reinstall the version the user rolled back from.
	std::optional<CfVersion> skipThrough;
	// Task 3.4: a per-machine update whose administrator prompt was declined. The automatic checks do not download it
	// again (so Windows does not ask at every exit); "Check now" does, and clears it.
	std::optional<CfVersion> declined;
	// Task 4.3: the running version as the last release check saw it published as stable (not a prerelease); unset when
	// it was listed as a prerelease, and kept as it was when the list did not show it. Gates the Electron Studio offer.
	std::optional<CfVersion> stableVersion;
	// Task 4.3: the answer to "Remove the older CertiFried Studio?" (retire-rules.hpp).
	RetireAnswer electronRetire = RetireAnswer::None;
	// Final review I3: a portable copy said "<v> is available" for this version (once per version by itself).
	std::optional<CfVersion> portableNotified;
};

UpdaterSettings loadSettings(const std::string &updaterJsonPath); // defaults when missing or malformed
bool saveSettings(const std::string &updaterJsonPath, const UpdaterSettings &s);

struct PendingUpdate {
	CfVersion version;
	std::string sha256;
	bool prerelease = true; // a pending.json without the field counts as a prerelease (fails closed)
};

std::optional<PendingUpdate> loadPending(const std::string &pendingJsonPath);
bool savePending(const std::string &pendingJsonPath, const PendingUpdate &p);

// Versions of <installedDir>/<v>.exe files; other names are ignored.
std::vector<CfVersion> listInstalledVersions(const std::string &installedDir);

// installed.json -> {"<version>": "<sha256 lowercase hex>"}. Keys are normalised ("v" dropped);
// entries whose key is not a version or whose value is not 64 hex digits are ignored, and
// malformed JSON gives an empty map.
std::map<std::string, std::string> parseInstalledRecords(const std::string &json);

// Rollback candidates: versions with both an <installedDir>/<v>.exe file and an installed.json record.
std::vector<CfVersion> recordedInstalledVersions(const std::string &installedDir);

// The recorded sha256 for <v>, or "" when there is none.
std::string installedRecordFor(const std::string &installedDir, const CfVersion &v);

// Written just before the updater starts an installer on exit, read and removed at the next start,
// so the app can tell whether that update or rollback actually installed (R29). The installer
// runs detached after the app has gone, so nothing else reports its result.
struct InstallAttempt {
	CfVersion from;
	CfVersion to;
	bool rollback = false;
	std::int64_t startedAt = 0; // unix seconds when the installer was started
	// Task 3.4: a per-machine install's Setup (it asks Windows for administrator rights), and Setup's process (pid and
	// creation time, a FILETIME value), so the next start can tell "still running" from "ended without a log".
	bool allUsers = false;
	std::uint32_t setupPid = 0;
	std::int64_t setupCreated = 0;
};

// nullopt when missing or malformed, including a record without startedAt.
std::optional<InstallAttempt> loadInstallAttempt(const std::string &path);
bool saveInstallAttempt(const std::string &path, const InstallAttempt &a);

// A record is acted on only within a day of being written (clock skew of 5 minutes allowed), so one
// left behind, e.g. by a rollback to a bridge that never reads it, can't cause a false notice later.
inline constexpr std::int64_t kInstallAttemptMaxAgeSecs = 24 * 60 * 60;
bool attemptIsFresh(const InstallAttempt &a, std::int64_t now);

enum class AttemptOutcome {
	Installed,    // the running version is the one the installer was to install
	NotInstalled, // still the version that started the installer: it stopped or failed
	Unrelated,    // some other version (installed by hand since): nothing to report
};

AttemptOutcome attemptOutcome(const InstallAttempt &a, const CfVersion &running);

// Lines certifried-studio.iss writes to the Setup log, before it restarts the app (keep in sync):
// the update stopped because the settings backup failed (spec 10.7: never install without a backup),
// or Setup finished installing (ssDone). Inno Setup itself ends every log with "Log closed.".
inline constexpr const char *kBackupFailedLogMarker = "CertiFried: update stopped: the settings backup failed";
inline constexpr const char *kSetupFinishedLogMarker = "CertiFried: setup finished";
inline constexpr const char *kInnoLogClosedMarker = "Log closed.";

enum class InstallLogState {
	NotFinished,  // no end marker (Setup still running, never started, or killed): don't act on it yet
	BackupFailed, // stopped before installing because the backup failed
	Succeeded,    // Setup reported a finished install
	EndedOther,   // Setup ended without either line (cancelled or a fatal error)
};

// Reads the end of a Setup log (pass the tail; the markers are near the end).
InstallLogState parseInstallLog(const std::string &logText);

// ---------------------------------------------------------------- Task 3.4: per-machine (all users) installs

// The first version whose installer installs for all users on /ALLUSERS (PrivilegesRequiredOverridesAllowed). A
// per-machine install never runs an older installer: that one would install a second, per-user copy.
inline constexpr CfVersion kMinAllUsersVersion{33, 0, 3, 96};

// True when the app folder is inside a Program Files folder, or is the InstallLocation of Inno Setup's uninstall
// entry in HKLM (an all-users install elsewhere).
bool isAllUsersInstall(const std::wstring &appDir, const std::vector<std::wstring> &programFilesDirs,
		       const std::wstring &hklmInstallLocation);

// The silent installer's arguments. Per-user: /SILENT /SUPPRESSMSGBOXES /NORESTART /RELAUNCH=1 /LOG=<path>. /SILENT
// (/VERYSILENT before cf.143) shows Setup's progress window and nothing else, so the user can see an update is being
// installed (Setup titles it "Updating CertiFried Studio" and says the app starts again by itself). Per-machine:
// /ALLUSERS too; Setup then asks Windows for administrator rights itself (its own UAC
// prompt), and starts the app again as the original user (ExecAsOriginalUser), never elevated.
std::vector<std::string> installerArguments(bool allUsers, const std::string &logPath);

// Whether an installer of this version may run for this install (per-machine: not below kMinAllUsersVersion).
bool installerFitsInstall(const CfVersion &installer, bool allUsers);

// True when a Setup log shows Setup got going: our PrepareToInstall line ("CertiFried: ..."), the settings backup
// ("Backing up "), or Inno's own install step ("Starting the installation process.").
bool installLogProgressed(const std::string &logText);

// At the next start: a per-machine Setup that ended without getting going: Windows asked for administrator rights and
// the answer was no (or Setup could not start). Either no log end at all (the elevated Setup never ran), or, ruling R41,
// a log that ended ("Log closed.") without any install step (the unelevated Setup logged before asking). Not when
// Setup still runs; per-user attempts never.
bool adminPromptDeclined(const InstallAttempt &a, InstallLogState log, bool setupStillRunning, bool logProgressed);

// Review I1: what the exit-time updater starts. None during a Restart elevated hand-off (the new elevated copy is
// starting; the update stays queued for a later exit); otherwise a requested rollback first, then a pending update.
// Final review I3: None, always, in a portable copy.
enum class ExitInstall { None, Rollback, Update };
ExitInstall exitInstall(bool portable, bool restartHandoff, bool rollbackRequested, bool pendingNewerUpdate);

// ---------------------------------------------------------------- Final review I3: portable copies

// A portable copy never downloads or runs Setup: Setup would install a per-user copy into
// %LOCALAPPDATA%\Programs\CertiFried Studio App with the settings in %APPDATA%\certifried-studio-app and restart into
// it, leaving the portable copy old and the person in another app with other settings. It checks, says the newer
// version is there and where the portable zip is, and offers no rollback. An installed copy downloads as before.
enum class UpdateAction { Download, NotifyOnly };
UpdateAction updateAction(bool portable);
bool rollbackAllowed(bool portable);
// CertiFried-Studio-<v>-Portable.zip, the release asset the CI publishes beside the Setup.
std::string portableZipName(const CfVersion &v);
// The status line and notice: "<v> is available ... download <zip> from the releases page ...".
std::string portableUpdateText(const CfVersion &available, const CfVersion &current);
// Whether an automatic check of a portable copy shows the notice for this version: once per version
// (UpdaterSettings::portableNotified). A manual check shows the text in the updates dialog instead.
bool notifyPortable(const UpdaterSettings &s, const CfVersion &available);

// The automatic checks skip a version whose administrator prompt was declined; a manual check does not.
bool skipDeclined(const UpdaterSettings &s, const CfVersion &version, bool manualCheck);

} // namespace cf
