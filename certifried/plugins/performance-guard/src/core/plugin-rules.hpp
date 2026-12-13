#pragma once

// Task 3.4, pure rules (no OBS, no Qt; Windows path comparison only):
//   - the plugins view (spec 10.4): which modules are third-party (their file is outside the app folder), the OBS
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

// A module is third-party when its file is not inside the app folder. libobs gives module paths relative to the exe
// folder ("../../obs-plugins/64bit/x.dll"), so a relative path is resolved against exeDir first. A path that cannot be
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

} // namespace cf::guard
