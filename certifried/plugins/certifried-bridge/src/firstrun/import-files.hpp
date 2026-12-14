#pragma once

// The first-run wizard's file work (Task 4.1): no libobs and no Qt, so it is unit tested on made-up folders
// (tests/firstrun-files-test.cpp). The wizard (wizard.hpp) decides what to do and when; these do it.
//
//   - Stock OBS Studio's settings folder and program folder are only read; nothing in them is ever written or moved.
//   - Folder copies use Windows' robocopy (like the installer, so the lists and options are the installer's own,
//     certifried/shared/obs-import-list.h): paths over 260 characters, links and junctions skipped (/XJ), no retries.
//     Each run has a deadline (kRobocopyTimeoutMs); robocopy is started without a window and inherits no handle.
//   - Everything written into the config root is either robocopy's copy or an atomic file replace.
//
// Windows only. Blocking: call from a place that may wait (the wizard's Finish, the app's close, the next start).

#include "firstrun/firstrun-rules.hpp"

#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace cf::firstrun {

constexpr DWORD kRobocopyTimeoutMs = 5 * 60 * 1000;
constexpr std::size_t kMaxListing = 4096;

// robocopy.exe from the system folder with `args` (robocopyArgs). Its exit code, or -1 when it did not start or did
// not end within timeoutMs (it is then ended).
int runRobocopy(const std::wstring &args, DWORD timeoutMs = kRobocopyTimeoutMs);
inline bool robocopyOk(int code)
{
	return code >= 0 && code < 8;
}

// The entries of one folder (not recursive, without . and ..), at most kMaxListing; empty when it cannot be read.
std::vector<ListedEntry> listDirectory(const std::filesystem::path &dir);
// A file's bytes when it exists and is at most maxBytes; nullopt otherwise (absent, unreadable, too big).
std::optional<std::string> readFileCapped(const std::filesystem::path &file, std::size_t maxBytes);
// The DLL exports obs_module_load (peExportsSymbol on the file; files over 1 GiB are not looked at).
bool isObsModuleFile(const std::filesystem::path &dll);

// ---- The backup before any import (spec 10.7): <config root>\backups\<yyyy-mm-dd_hhnnss>-before-first-run, the
// installer's BackupSettings rule: without backups\, updates\, logs\, crashes\, profiler_data\,
// plugin_config\certifried-bridge\pending, studio\voice\models, studio\voice\cuda-*, studio\logs, and the obs-browser
// profile's caches (CF_BROWSER_CACHE_DIRS). The app's own browser holds parts of its profile open while it runs, so a
// file there that cannot be copied does not fail the backup (it is logged by the caller as "partly"); anything else
// that fails removes the incomplete backup. A good backup prunes backups\ to the newest kKeepBackups of the version and
// first-run backups (isPrunableBackupName); milestone backups stay (final review I5).
struct BackupResult {
	bool ok = false;
	std::string name;                // the backup folder's name ("" when there was nothing to back up)
	bool browserPartial = false;     // some obs-browser profile files were in use
	std::vector<std::string> pruned; // older backups deleted
};
BackupResult backupConfigRoot(const std::filesystem::path &configRoot, const std::tm &now);

// ---- OBS Studio's settings (CF_OBS_IMPORT_DIRS and CF_OBS_IMPORT_FILES), without plugin_config\obs-browser, then
// the installer's script path rule on the collections copied from OBS Studio (the top-level basic\scenes\*.json).
struct SettingsCopy {
	bool ok = true;
	std::vector<std::string> failed; // items that were not (fully) copied
	int scriptsChanged = 0;
	int scriptsLeftAlone = 0;
};
SettingsCopy copyObsSettings(const std::filesystem::path &stockDir, const std::filesystem::path &configRoot);
// plugin_config\obs-browser (the browser docks' logins) without its caches. Only while the app's browser does not run.
bool copyBrowserProfile(const std::filesystem::path &stockDir, const std::filesystem::path &configRoot);

// ---- Third-party plugins (spec 10.4)

// True when this user can make a folder in `dir` (or, when it does not exist yet, in its nearest existing parent): a
// uniquely named folder is made and removed again. Nothing is elevated.
bool folderWritable(const std::filesystem::path &dir);
enum class PluginCopyStatus { Copied, AlreadyThere, Failed };
// <stockProgramDir>\obs-plugins\64bit\<name>.dll (an OBS module) to pluginBinaryDir(target, name, portable), and
// <stockProgramDir>\data\obs-plugins\<name>\ to <target>\<name>\data. Never into an existing <target>\<name>; a copy
// that fails removes the folder it made.
PluginCopyStatus copyPlugin(const std::filesystem::path &stockProgramDir, const std::wstring &name,
			    const std::filesystem::path &target, bool portable);

// The revised ruling's elevated helper. A runner starts `exe` with `args` elevated and waits for it: started=false when
// it did not run (the person declined Windows' prompt, or it could not be shown); else its exit code (-1: unknown or it
// did not end in time). The default runner is ShellExecuteExW with the "runas" verb, waiting at most
// kRobocopyTimeoutMs after the prompt was answered.
struct ElevatedRun {
	bool started = false;
	int exitCode = -1;
	DWORD error = 0; // when not started: ERROR_CANCELLED (1223) when the person declined
};
using ElevatedRunner = std::function<ElevatedRun(const std::wstring &exe, const std::wstring &args)>;
// The call that shows Windows' prompt and starts the helper (ShellExecuteExW by default; tests inject one): true when it
// started, else false with the Windows error code.
using ShellLaunch = std::function<bool(SHELLEXECUTEINFOW &sei, DWORD &error)>;
// `owner` (final review m4): the window Windows' prompt belongs to (the wizard), as the call now runs on a worker.
ElevatedRun runElevated(const std::wstring &exe, const std::wstring &args, const ShellLaunch &launch = {},
			HWND owner = nullptr);
// The plugins, staged as this user in a new folder under %TEMP% (copyPlugin's layout), then ONE elevated robocopy of
// that folder into `target` (elevatedCopyArgs; never overwrites). The staging folder is removed afterwards. `copied` gets
// the plugins whose DLL is in `target` afterwards. A helper that did not start is Declined for ERROR_CANCELLED, else
// Failed. The helper never touches the config root, so an administrator who
// answers the prompt for a standard user (over the shoulder) owns only the files in the plugin folder.
ElevatedCopy copyPluginsElevated(const std::filesystem::path &stockProgramDir, const std::vector<std::wstring> &names,
				 const std::filesystem::path &target, const ElevatedRunner &runner,
				 std::vector<std::wstring> *copied);

// ---- Profile files

// The ini file with each change set (iniSet); false when it is missing, unreadable, over 1 MiB or cannot be written.
bool applyIniChanges(const std::filesystem::path &iniFile, const std::vector<ConfigChange> &changes);
// streamEncoder.json (Advanced output mode) with "bitrate" set; a missing file is made.
bool applyStreamBitrate(const std::filesystem::path &jsonFile, std::uint32_t kbps);

// ---- The plan, applied when the app closes (after OBS saved its settings; OBS's own restart follows)

struct CloseResult {
	bool copied = false;            // OBS Studio's settings were copied (also partly)
	bool browserPending = false;    // OBS Studio has a browser profile, to copy at the next start
	std::vector<std::string> lines; // for the summary at the next start
};
// copySettings: copyObsSettings. Then the profile the app loads next ([Basic] ProfileDir of the config root's user.ini,
// else global.ini): hybridMp4 switches a plain MP4 recording (plainMp4RecordingKey of that profile, as it is now);
// applyTier writes tierChanges with tierVideo for that profile's canvas as it is then (an imported profile keeps it unless
// plan.shrinkCanvas) (Advanced mode: the first of advancedEncoderIds() in registeredEncoders, and the bitrate in
// streamEncoder.json).
CloseResult applyPlanAtClose(const PendingPlan &plan, const std::filesystem::path &stockDir,
			     const std::filesystem::path &configRoot, const std::vector<std::string> &registeredEncoders);

// ---- The trigger's markers (fix round 1): Setup copied OBS Studio's settings (written by the installer's
// CopyObsSettings), and the wizard done for this config root (written when it finishes or is closed).
bool setupCopiedObs(const std::filesystem::path &configRoot);
bool firstRunDone(const std::filesystem::path &configRoot);
bool markFirstRunDone(const std::filesystem::path &configRoot);

// ---- <config root>\plugin_config\certifried-bridge\first-run.json

std::filesystem::path nextStartFile(const std::filesystem::path &configRoot);
// nullopt when there is none or it is not a valid v1 file (it is then ignored).
std::optional<NextStart> readNextStart(const std::filesystem::path &configRoot);
bool writeNextStart(const std::filesystem::path &configRoot, const NextStart &n);
bool removeNextStart(const std::filesystem::path &configRoot);

} // namespace cf::firstrun
