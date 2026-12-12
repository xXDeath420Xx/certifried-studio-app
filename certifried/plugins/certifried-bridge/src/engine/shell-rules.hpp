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
//   shell.runScript {file, args[], cwd?}
//                                 (Task 2.10b) a batch file run by Windows' own cmd.exe with every argument quoted for
//                                 cmd (checkRunScript, scriptCommandLine), outside the job.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cf {

// "C:\..." or "C:/..." (pc-run.js FULL_PATH_RE = /^[A-Za-z]:[\\/]/).
bool isFullDrivePath(std::wstring_view path);

// "" when shell.open may open it, else why not (answered as error 'bad_params'; nothing is opened). A URL must not
// hold a quote, whitespace or a control character; a path must not hold a quote or a control character.
std::string checkOpenTarget(std::wstring_view target);

// "" when shell.launch may start it, else the refusal text. cwd may be empty (none given). Programs that read their
// command line again as script are refused as `file`: cmd.exe, powershell.exe, pwsh.exe (any folder, any case) and
// whatever `comSpec` (%ComSpec%) names, because an argument would become code there.
std::string checkLaunch(std::wstring_view file, const std::vector<std::wstring> &args, std::wstring_view cwd,
			std::wstring_view comSpec = std::wstring_view());

// shell.runScript (Task 2.10b, ruling R20b): "" when it may run, else the refusal text. `file` is a batch file (.bat,
// .cmd) named by its full drive path (no ':' after the drive: an alternate data stream); cwd as checkLaunch's. Neither the path nor any argument may hold % (cmd expands
// %VAR% even inside quotes), a quote (it would end the quoted part) or a control character (CR and LF end cmd's
// command; C0, DEL, C1).
std::string checkRunScript(std::wstring_view file, const std::vector<std::wstring> &args, std::wstring_view cwd);

// The command line that runs a checked batch file through cmd.exe:
//   <cmdExe> /d /v:off /s /c ""<file>" "<arg>" ..."
// /d: no AutoRun commands; /v:off: no !VAR! expansion; /s /c: cmd strips the outer pair of quotes and runs the rest. The
// script and every argument are quoted, so cmd's metacharacters (& | < > ^ ( ) !) are text, never commands, and every
// quote on the line comes in pairs (an argument cannot end another's quoted part). Backslashes before an argument's
// closing quote are doubled (a program the script passes "%1" to reads them back as typed, as Rust's std does since
// CVE-2024-24576).
std::wstring scriptCommandLine(std::wstring_view cmdExe, std::wstring_view file, const std::vector<std::wstring> &args);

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
// chosen when its parent is the engine, it was created while the engine ran (after engineCreated and before
// engineExited; an unknown exit time, 0, chooses nothing), and its image lies inside one of `roots` (studio-engine's
// folder, Studio's userData), compared case-insensitively. Anything else (a program the user opened, a process whose
// parent pid was reused, another process's child) is never chosen. The caller passes long path names on both sides.
std::vector<std::uint32_t> engineHelpersToEnd(const std::vector<ProcessEntry> &processes, std::uint32_t enginePid,
					      std::uint64_t engineCreated, std::uint64_t engineExited,
					      const std::vector<std::wstring> &roots);

} // namespace cf
