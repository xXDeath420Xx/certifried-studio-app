#pragma once

// Pure rules for the bridge's shell host methods and for ending studio-engine's helpers (Task 2.6 fix round 1, R20).
// No libobs, no Windows calls: unit tested in tests/shell-rules-test.cpp.
//
//   shell.open {target}           a web link (http, https) or a file or folder named by its full drive path, opened by
//                                 the app (ShellExecuteExW), outside studio-engine's job. Result: '' or an error text,
//                                 as Electron's shell.openPath.
//   shell.launch {file, args[], cwd?, hidden?}
//                                 a program (.exe) named by its full drive path, started by the app (CreateProcessW),
//                                 outside the job. Paths follow pc-run.js FULL_PATH_RE: never relative, drive-relative, a
//                                 device path or a share.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cf {

// "C:\..." or "C:/..." (pc-run.js FULL_PATH_RE = /^[A-Za-z]:[\\/]/).
bool isFullDrivePath(std::wstring_view path);

// "" when shell.open may open it, else the text it answers instead (never opened).
std::string checkOpenTarget(std::wstring_view target);

// "" when shell.launch may start it, else the refusal text. cwd may be empty (none given).
std::string checkLaunch(std::wstring_view file, const std::vector<std::wstring> &args, std::wstring_view cwd);

// One argument as CommandLineToArgvW reads it back (and as libuv quotes it).
std::wstring quoteArg(std::wstring_view arg);
// The quoted program, then each quoted argument, separated by spaces.
std::wstring commandLine(std::wstring_view file, const std::vector<std::wstring> &args);

// ShellExecuteExW failures as the engine's openPath words them (electron-shim.js openError): seCode is hInstApp.
std::string shellOpenError(long long seCode, unsigned long lastError);

struct ProcessEntry {
	std::uint32_t pid = 0;
	std::uint32_t parentPid = 0;
	std::uint64_t created = 0; // FILETIME as 100 ns units
	std::wstring image;        // full image path
};

// After studio-engine exits: the processes it started itself that belong to Studio, and only those. A process is
// chosen when its parent is the engine, it was created after the engine, and its image lies inside one of `roots`
// (studio-engine's folder, Studio's userData), compared case-insensitively. Anything else (a program the user opened,
// a reused pid, another process's child) is never chosen.
std::vector<std::uint32_t> engineHelpersToEnd(const std::vector<ProcessEntry> &processes, std::uint32_t enginePid,
					      std::uint64_t engineCreated, const std::vector<std::wstring> &roots);

} // namespace cf
