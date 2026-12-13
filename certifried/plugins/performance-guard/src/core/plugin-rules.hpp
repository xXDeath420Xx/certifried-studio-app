#pragma once

// Task 3.4, pure rules (no OBS, no Qt; Windows path comparison only):
//   - the plugins view (spec 10.4): which modules are third-party (not shipped with the app), the OBS
//     version a module declares (obs_module_ver), and which modules the last crash logs name;
//   - the GPU priority explanation (spec 10.1): what OBS's log says about "D3D11 GPU priority", and when the dock offers
//     "Restart elevated".

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cf::guard {

// ---------------------------------------------------------------- paths

// certifried/shared/path-rules.hpp (shared with the bridge's diagnostics and updater):
// '/' -> '\', a leading \\?\ dropped, trailing separators removed (a drive root keeps its "X:\").
std::wstring normalizePath(const std::wstring &path);

// True when path is inside dir (not dir itself): compared case-insensitively (ordinal, as NTFS does), with a trailing
// separator, so "...\CertiFried Studio App2\x.dll" is not inside "...\CertiFried Studio App". Both are normalised first;
// an empty or relative dir contains nothing.
bool isUnderDir(const std::wstring &path, const std::wstring &dir);

// A module is third-party when the app does not ship it (cf_paths::isBundledModule, Task 4.4a): only the core modules
// in <app>\core\ and the app's own two in <app>\obs-plugins\64bit are its own, so a plugin in <app>\plugins\ (a portable
// copy's plugin folder) is third-party too. libobs gives module paths relative to the exe folder
// ("../../core/obs-ffmpeg/obs-ffmpeg.dll"), so a relative path is resolved against exeDir first. A path that cannot be
// resolved counts as third-party (it is shown rather than hidden).
bool moduleIsThirdParty(const std::wstring &binaryPath, const std::wstring &exeDir, const std::wstring &appDir);

// ---------------------------------------------------------------- modules

// "major.minor.patch" of a version from obs_module_ver() (MAKE_SEMANTIC_VERSION: major << 24 | minor << 16 | patch);
// "unknown" for 0.
std::string formatApiVersion(uint32_t version);

// ---------------------------------------------------------------- crash logs

// The newest n of OBS's crash log file names ("Crash YYYY-MM-DD HH-MM-SS.txt"; others are ignored), newest first. The
// date in the name sorts as text.
std::vector<std::string> newestCrashLogs(std::vector<std::string> names, size_t n);

// The modules one OBS crash log (libobs/obs-win-crash-handler.c) blames, lower case, without duplicates: the module of
// the fault address ("Fault address: <addr> (<path>)") and every module in the crashed thread's stack ("Thread <id>: ...
// (Crashed)", frames "<6 hex columns> <module>!..."). The other threads (mostly idle waits) and the "Loaded modules:"
// list name every module and are not read. "<unknown>" is never returned. At most kCrashModulesMax names.
inline constexpr size_t kCrashModulesMax = 256;
std::vector<std::string> crashLogModules(const std::string &text);

// ---------------------------------------------------------------- GPU priority (spec 10.1)

enum class GpuPriority {
	Success,       // "D3D11 GPU priority setup success": OBS raised its graphics priority
	FailedNoAdmin, // "D3D11 GPU priority setup failed (not admin?)": Windows refused because the app is not elevated
	Absent,        // neither (an Intel GPU, where OBS does not try; OpenGL; or the log could not be read)
};
inline constexpr const char *kGpuPrioritySuccessLine = "D3D11 GPU priority setup success";
inline constexpr const char *kGpuPriorityFailedLine = "D3D11 GPU priority setup failed (not admin?)";

// From the start of this run's OBS log. Success wins when both appear (a device rebuilt after elevation cannot happen,
// but the success line is the one that counts).
GpuPriority gpuPriorityFromLog(const std::string &logText);

// The dock offers the explanation and "Restart elevated" when the success line is absent and frames were late to render
// this run (render_lag was seen), only when elevation would help: OBS tried and Windows refused for want of
// administrator rights, and this copy is not elevated already.
bool offerElevation(GpuPriority priority, bool renderLagSeen, bool elevated);

// Fix round 1 (review I1, I3): what the dock's graphics priority section shows.
//   show:    offerElevation() (the explanation);
//   button:  "Restart elevated" exists only for a split-token administrator (TokenElevationTypeLimited): a UAC "yes"
//            then elevates the same user. A standard account would be asked for another account's password and the
//            app would come back as that account with its empty settings: no button, kElevationNoteOtherAccount;
//   enabled: not while an output is busy (kElevationNoteBusy), not while an update or rollback is queued, which this
//            close would start (kElevationNoteUpdateQueued), not while Windows is still asking (pending).
struct ElevationOffer {
	bool show = false;
	bool button = false;
	bool enabled = false;
	std::string note; // one sentence under the explanation, or ""
};
inline constexpr const char *kElevationNoteBusy = "Available after you stop.";
inline constexpr const char *kElevationNoteUpdateQueued =
	"An update or rollback is waiting to install when CertiFried Studio closes, and Restart elevated would start "
	"it now. Close and reopen CertiFried Studio once to install it; then Restart elevated is available.";
inline constexpr const char *kElevationNoteOtherAccount =
	"This Windows account cannot raise it with a simple yes: Windows would ask for another account's password, and "
	"CertiFried Studio would then open with that account's settings. Start CertiFried Studio as administrator "
	"yourself (right-click it, Run as administrator) with your own administrator account, or ask the PC's "
	"administrator to install it for all users.";
ElevationOffer elevationOffer(GpuPriority priority, bool renderLagSeen, bool elevated, bool splitTokenAdmin,
			      bool outputsBusy, bool installQueued, bool requestPending);

} // namespace cf::guard
