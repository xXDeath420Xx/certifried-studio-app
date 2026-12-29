#pragma once

// Pure pieces of running headless Veyra (Task 5.4): finding the person's Veyra install the way Veyra itself lays it out,
// the exact command line and environment veyra-headless.exe gets, its ready line, and when the bridge starts it, keeps
// it, and lets it go. No libobs: unit tested in tests/veyra-rules-test.cpp (on folders made in %TEMP%).
//
// A managed Veyra install (the official installer's or the portable package's, veyra-fork
// include/veyra/base/PortableLayout.h) is:
//   <root>\portable-package.txt      "VEYRA_PORTABLE_V1\nNVIDIA\n" or "...\nAMD\n"
//   <root>\current-version.txt       "<current>\n<previous>\n" (previous may be empty), at most 128 bytes
//   <root>\Veyra.exe                 the launcher
//   <root>\versions\<current>\       the program (veyra_qml_ui.exe) and the vendor runtimes, read only
//   <root>\runtime_local\user-data-2.0.0\   the profile the Veyra window uses (settings, presets, its lock)
// The runtime families are found as the headless exe finds them (veyra-fork apps/veyra-headless/HeadlessControl.cpp
// findVendorRuntimes): NVIDIA NGX in <version>\runtime\experimental with runtime\config\ngx-local.json (or
// runtime_local\nvidia when there is no runtime\), AMD FidelityFX and Intel XeSS under <version>\runtime_local.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cf::veyra {

// current-version.txt's first line when the file is well formed (PortableLayout.h installedVersions), else nullopt.
std::optional<std::string> parseCurrentVersion(std::string_view fileText);
// A version folder name: "X.Y.Z" or "X.Y.Z-<12 lowercase hex>" (PortableLayout.h versionFromDirectory).
bool validVersionName(std::string_view name);
// portable-package.txt -> "NVIDIA", "AMD", or "" when it is not a Veyra package marker.
std::string packageFlavor(std::string_view markerText);
// A local absolute folder headless Veyra accepts for --runtime-root and the profile (fork validRuntimeRoot): X:\...,
// not a drive root, no UNC or \\?\, no "." or ".." parts, no part ending in '.' or ' ', no ':' streams or device names,
// no control characters or "*?<>|.
bool validLocalFolder(const std::wstring &path);

struct VeyraInstall {
	std::filesystem::path root;       // the install folder
	std::filesystem::path versionDir; // <root>\versions\<current>: --runtime-root
	std::filesystem::path dataDir;    // <root>\runtime_local\user-data-2.0.0: --data-dir (the window's own profile)
	std::string version, flavor;
	bool nvidia = false, amd = false, intel = false;
};

// The install at `root`, when it is one (marker, current-version.txt, an existing version folder, valid local paths).
// Reads at most a few small files; never writes, never throws.
std::optional<VeyraInstall> installAt(const std::filesystem::path &root);

// The install root for a Veyra program path: <root>\Veyra.exe, or <root>\versions\<version>\veyra_qml_ui.exe.
// Empty for anything else.
std::filesystem::path rootFromProgram(const std::filesystem::path &exe);
// The program of a Run-key command (Veyra's own "Start Veyra when you sign in to Windows" writes "\"<path>\"").
std::filesystem::path programFromCommand(const std::wstring &command);

// Inno Setup uninstall keys of the official installer (AppId Veyra.Win64.<flavor>).
const std::vector<std::wstring> &uninstallKeyNames();

// ---- The child ------------------------------------------------------------------------------------------------------

// One argument quoted for CommandLineToArgvW: backslashes before a quote and at the end are doubled.
std::wstring quoteArg(const std::wstring &arg);

struct HeadlessArgs {
	std::filesystem::path exe;
	std::string session; // 16 hex
	std::filesystem::path dataDir, runtimeRoot;
	uint32_t parentPid = 0;
};
// "<exe>" --session <s> --control-port 0 --data-dir "<d>" --runtime-root "<r>" --parent-pid <pid>
std::wstring headlessCommandLine(const HeadlessArgs &a);

// Why the paths must not be used (empty when they are fine): --data-dir and --runtime-root must be valid local folders,
// the profile must not be inside the runtime root (the exe refuses that), and neither may be inside the app's own
// install folder (the installer deletes <app>\veyra-headless on every update). The runtime root (the folder the exe
// loads vendor DLLs from) must not be inside any of `refused` either: the bridge passes %TEMP%, Downloads and the
// scene-collection folder, places where a file can land without being installed (Task 5.4 security ruling).
// Compared lexically and resolved (junctions, 8.3 names), without case.
std::string pathProblem(const std::filesystem::path &dataDir, const std::filesystem::path &runtimeRoot,
			const std::filesystem::path &appDir, const std::vector<std::filesystem::path> &refused = {});

// The app's environment block (NUL-separated, double-NUL-terminated) for the child: every VEYRA_TEST_* variable
// (any case) is left out, so no test switch ever reaches veyra-headless.exe.
std::vector<wchar_t> childEnvironment(const wchar_t *block);

struct ReadyLine {
	bool ok = false; // {"ready":true,"port":<1..65535>}
	int port = 0;
	std::string error; // {"ready":false,"error":"..."}, made safe, at most 200 bytes
};
ReadyLine parseReadyLine(std::string_view line);

// 16 hex digits / a 64-character hex token from random bytes.
std::string sessionFromBytes(const unsigned char bytes[8]);
std::string tokenFromBytes(const unsigned char bytes[32]);

// ---- When it runs ---------------------------------------------------------------------------------------------------

using Ms = std::chrono::milliseconds;

// The sources call certifried_veyra_ensure about once a second while they want Veyra (shown, or "keep running when
// hidden", or in their 10 s stop delay). Wanted: a call within the last 15 s. Idle: no call for 5 minutes while the
// child runs: it is asked to quit. While the app's picture is used for nothing (services/app-use.hpp) nobody can come back
// to it with a scene switch, so 20 s are enough then, and its graphics memory is free again.
// A child that ends by itself is started again (after the backoff) only while wanted.
class Demand {
public:
	static constexpr Ms kWantedFor{15 * 1000};
	static constexpr Ms kIdleQuit{5 * 60 * 1000};
	static constexpr Ms kUnseenQuit{20 * 1000};

	explicit Demand(Ms wantedFor = kWantedFor, Ms idleQuit = kIdleQuit, Ms unseenQuit = kUnseenQuit)
		: wantedFor_(wantedFor), idleQuit_(idleQuit), unseenQuit_(unseenQuit)
	{
	}
	void appUsed(bool used) { appUsed_ = used; }
	void wanted(Ms now) { last_ = now; any_ = true; }
	bool isWanted(Ms now) const { return any_ && now - last_ < wantedFor_; }
	bool idle(Ms now) const { return !any_ || now - last_ >= (appUsed_ ? idleQuit_ : unseenQuit_); }

private:
	Ms wantedFor_, idleQuit_, unseenQuit_;
	bool appUsed_ = true;
	Ms last_{0};
	bool any_ = false;
};

// The JSON certifried_veyra_ensure / certifried_veyra_info return (the source's control-rules.hpp parseBridgeAnswer):
// {"state": "no_exe"|"no_install"|"off"|"starting"|"ready"|"failed", "text": string,
//  "install": {"found", "nvidia", "amd", "intel"}, and with "ready" from ensure only: "port", "session", "token"}.
struct HostView {
	std::string state;
	std::string text;
	std::optional<VeyraInstall> install;
	int port = 0;
	std::string session, token; // only for ensure
};
std::string hostJson(const HostView &v);

} // namespace cf::veyra
