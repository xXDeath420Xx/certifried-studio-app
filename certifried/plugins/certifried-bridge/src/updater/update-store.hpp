#pragma once

// Pending/installed bookkeeping for the updater. Pure logic, no libobs.
//
// Layout (config root = %APPDATA%\certifried-studio-app, or the portable config folder):
//   <root>/plugin_config/certifried-bridge/updater.json      {channel, lastCheck[, skipThrough]}
//   <root>/plugin_config/certifried-bridge/pending/CertiFried-Studio-<v>-Setup.exe
//   <root>/plugin_config/certifried-bridge/pending.json      {version, sha256, prerelease}
//   <root>/updates/installed/<v>.exe                          written by the installer (Task 8)
//   <root>/updates/installed/installed.json                   {"<v>": "<sha256>"}, written by the installer (R23)
//   <root>/plugin_config/certifried-bridge/install-attempt.json  {from, to, kind}, see InstallAttempt (R29)
//   <root>/updates/last-install.log                           Setup log of the last update or rollback (R29)
//
// Paths are UTF-8 std::strings.

#include "releases.hpp"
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

} // namespace cf
