#pragma once

// Elevation helpers (Task 3.4), header-only and Windows only (no Qt, no libobs). Used by rules E01/E02
// (frontend/obs-main.cpp, included by a relative path), by the performance guard's "Restart elevated" (src/elevation.cpp)
// and by the guard's unit test (tests/elevation-test.cpp), so all three run the very same code.
//
// Hand-off. "Restart elevated" starts a second copy of this exe through ShellExecuteExW("runas") with exactly one
// argument, --cf-wait-pid=<pid of the copy that asks>, and closes that copy only once ShellExecuteExW succeeded. The app
// holds Local\CertiFriedStudio-App (rule M01) and OBS's single-instance mutex until it ends, so the elevated copy would
// otherwise refuse itself as "already running". Rule E02 runs in main() before libobs, Qt or OBS's switch parser see
// argv (and before rule D03): it takes the argument out of argv and waits, at most kHandoffWaitMs, for that process to
// end. It waits only when the pid names a live process that runs this very exe (long paths, compared case-insensitively)
// and is not this process; any other number is ignored and the copy starts as usual. If that copy still runs after the
// wait, this one shows its own box (OK only) and exits 0: never OBS's "already running" box with "Launch Anyway".
// Restart elevated is offered only to a split-token administrator (processElevationType() == Limited), so a UAC "yes"
// elevates the same user, never another account's (over-the-shoulder). A command line with --cf-wait-pid
// in it that is not exactly "<exe> --cf-wait-pid=<1-10 digits>", the same in the wide and the narrow (best-fit ANSI)
// argv, starts nothing (exit 0): like D03's --cf-link, nothing can be smuggled in next to it, and it never helps a crafted
// certifried-studio:// link past D03's own check (E02 runs first and refuses such a line).
//
// Nothing here elevates anything by itself; there is no scheduled task and no silent elevated start (spec 10.1).

#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")

namespace cf_elevation {

constexpr const wchar_t *kWaitPidPrefix = L"--cf-wait-pid=";
constexpr size_t kWaitPidPrefixLen = 14;
constexpr DWORD kHandoffWaitMs = 30000;

// True when this process runs with an elevated (administrator) token.
inline bool processElevated()
{
	HANDLE token = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
		return false;
	}
	TOKEN_ELEVATION elevation{};
	DWORD size = 0;
	const bool ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) &&
			elevation.TokenIsElevated != 0;
	CloseHandle(token);
	return ok;
}

// "--cf-wait-pid=<pid>" for this process.
inline std::wstring handoffArgument(DWORD pid)
{
	return std::wstring(kWaitPidPrefix) + std::to_wstring(pid);
}

// The pid in "--cf-wait-pid=<digits>": 1 to 10 ASCII digits, no sign, no leading zero, no spaces, 1..0xFFFFFFFF.
// nullopt for anything else (including the bare switch).
inline std::optional<DWORD> parseWaitPid(const std::wstring &arg)
{
	if (arg.size() <= kWaitPidPrefixLen || arg.size() > kWaitPidPrefixLen + 10 ||
	    arg.compare(0, kWaitPidPrefixLen, kWaitPidPrefix) != 0) {
		return std::nullopt;
	}
	uint64_t value = 0;
	for (size_t i = kWaitPidPrefixLen; i < arg.size(); ++i) {
		const wchar_t c = arg[i];
		if (c < L'0' || c > L'9') {
			return std::nullopt;
		}
		if (i == kWaitPidPrefixLen && c == L'0') {
			return std::nullopt;
		}
		value = value * 10 + static_cast<uint64_t>(c - L'0');
	}
	if (value == 0 || value > 0xFFFFFFFFull) {
		return std::nullopt;
	}
	return static_cast<DWORD>(value);
}

// True when s mentions the switch at all (so a malformed one is noticed, not ignored).
inline bool mentionsWaitPid(const wchar_t *s)
{
	return s && std::wcsncmp(s, L"--cf-wait-pid", 13) == 0;
}
inline bool mentionsWaitPid(const char *s)
{
	return s && std::strncmp(s, "--cf-wait-pid", 13) == 0;
}

enum class HandoffArgs {
	None,   // no --cf-wait-pid anywhere: nothing changes
	Wait,   // exactly "<exe> --cf-wait-pid=<pid>" in both argv: pid set, argc made 1
	Refuse, // --cf-wait-pid in a command line of any other shape: start nothing
};

// The rule on a given wide argv (from CommandLineToArgvW) and the narrow argv main() got. On Wait, the argument is taken
// out (argc = 1, argv[1] = nullptr), so libobs, Qt's arguments() and so OBS's restart list never hold it.
inline HandoffArgs classifyHandoff(const std::vector<std::wstring> &wargv, int &argc, char **argv, DWORD &pid)
{
	bool wide = false;
	for (size_t i = 1; i < wargv.size(); ++i) {
		wide = wide || mentionsWaitPid(wargv[i].c_str());
	}
	bool narrow = false;
	for (int i = 1; i < argc; ++i) {
		narrow = narrow || mentionsWaitPid(argv[i]);
	}
	if (!wide && !narrow) {
		return HandoffArgs::None;
	}
	if (wargv.size() != 2 || argc != 2 || !argv[1]) {
		return HandoffArgs::Refuse;
	}
	const std::optional<DWORD> parsed = parseWaitPid(wargv[1]);
	if (!parsed) {
		return HandoffArgs::Refuse;
	}
	std::string ascii;
	for (wchar_t c : wargv[1]) {
		ascii += static_cast<char>(c); // parseWaitPid allowed ASCII only
	}
	if (ascii != argv[1]) {
		return HandoffArgs::Refuse;
	}
	pid = *parsed;
	argc = 1;
	argv[1] = nullptr;
	return HandoffArgs::Wait;
}

// A path in its long form (an exe started through an 8.3 path such as C:\PROGRA~1\... is still this exe).
inline std::wstring longPath(const std::wstring &path)
{
	std::wstring p = path;
	if (p.rfind(L"\\\\?\\", 0) == 0) {
		p = p.substr(4);
	}
	std::vector<wchar_t> buf(32768);
	const DWORD n = GetLongPathNameW(p.c_str(), buf.data(), static_cast<DWORD>(buf.size()));
	return n > 0 && n < buf.size() ? std::wstring(buf.data(), n) : p;
}

inline bool samePath(const std::wstring &a, const std::wstring &b)
{
	return !a.empty() && !b.empty() &&
	       CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()),
				    TRUE) == CSTR_EQUAL;
}

// This process's exe, long form; empty when Windows cannot say.
inline std::wstring ownExePath()
{
	std::vector<wchar_t> buf(32768);
	const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
	if (n == 0 || n >= buf.size()) {
		return {};
	}
	return longPath(std::wstring(buf.data(), n));
}

// The exe of an open process (PROCESS_QUERY_LIMITED_INFORMATION), long form; empty on failure.
inline std::wstring processExePath(HANDLE process)
{
	std::vector<wchar_t> buf(32768);
	DWORD n = static_cast<DWORD>(buf.size());
	if (!QueryFullProcessImageNameW(process, 0, buf.data(), &n) || n == 0) {
		return {};
	}
	return longPath(std::wstring(buf.data(), n));
}

enum class HandoffWait {
	NotOurs,  // no such process, this process, another program, or it cannot be opened: no wait
	Exited,   // it ran this exe and has ended
	TimedOut, // it still runs after timeoutMs
};

// Waits at most timeoutMs for pid to end, only when it is a live process of this very exe other than this one.
inline HandoffWait waitForHandoff(DWORD pid, DWORD timeoutMs)
{
	if (pid == 0 || pid == GetCurrentProcessId()) {
		return HandoffWait::NotOurs;
	}
	HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!process) {
		return HandoffWait::NotOurs;
	}
	HandoffWait result = HandoffWait::NotOurs;
	const std::wstring self = ownExePath();
	if (samePath(processExePath(process), self)) {
		result = WaitForSingleObject(process, timeoutMs) == WAIT_OBJECT_0 ? HandoffWait::Exited
										  : HandoffWait::TimedOut;
	}
	CloseHandle(process);
	return result;
}

// Review I2: the copy that asked is still running after the wait (an output started while Windows asked, or it took
// longer than 30 s to close). This copy must never reach OBS's stock "already running" box, whose "Launch Anyway" would
// start a second instance next to a live one: it says so in its own box (OK only) and exits 0. There is no log file
// yet at this point (OBS makes it later), so the outcome goes to the debugger output too.
inline void notifyHandoffTimedOut()
{
	OutputDebugStringW(L"CertiFried: Restart elevated: the copy that asked is still running; this copy exits\n");
	MessageBoxW(nullptr,
		    L"CertiFried Studio is still running, so the copy started as administrator did not open.\n\n"
		    L"Nothing was changed. To run it as administrator, close CertiFried Studio first, then use "
		    L"\"Restart elevated\" again.",
		    L"CertiFried Studio", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
}

// After a valid hand-off: go on (true) when the copy that asked has ended or was not ours to wait for; when it still
// runs after timeoutMs, notify() and stop (false: main() returns 0).
inline bool continueAfterHandoff(DWORD pid, DWORD timeoutMs, void (*notify)() = notifyHandoffTimedOut,
				 HandoffWait *waited = nullptr)
{
	const HandoffWait w = waitForHandoff(pid, timeoutMs);
	if (waited) {
		*waited = w;
	}
	if (w == HandoffWait::TimedOut) {
		if (notify) {
			notify();
		}
		return false;
	}
	return true;
}

// The token's elevation type: TokenElevationTypeLimited is a split-token administrator running unelevated, where a UAC
// "yes" elevates the same user. TokenElevationTypeDefault on an unelevated process is a standard account (UAC asks
// for another account's password: over-the-shoulder) or UAC off; Full is already elevated. Default when unknown.
inline TOKEN_ELEVATION_TYPE processElevationType()
{
	HANDLE token = nullptr;
	TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
	if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
		DWORD size = 0;
		if (!GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size)) {
			type = TokenElevationTypeDefault;
		}
		CloseHandle(token);
	}
	return type;
}

// Rule E02's one call. False: a malformed --cf-wait-pid command line, or (review I2) the copy that asked still runs
// after kHandoffWaitMs; main() returns 0 and starts nothing. True: go on. *waited, when given, gets the outcome.
inline bool takeHandoffAndWait(int &argc, char **argv, HandoffWait *waited = nullptr)
{
	std::vector<std::wstring> wargv;
	int wargc = 0;
	LPWSTR *raw = CommandLineToArgvW(GetCommandLineW(), &wargc);
	for (int i = 0; raw && i < wargc; ++i) {
		wargv.emplace_back(raw[i]);
	}
	if (raw) {
		LocalFree(raw);
	}
	DWORD pid = 0;
	switch (classifyHandoff(wargv, argc, argv, pid)) {
	case HandoffArgs::None:
		return true;
	case HandoffArgs::Refuse:
		return false;
	case HandoffArgs::Wait:
		return continueAfterHandoff(pid, kHandoffWaitMs, notifyHandoffTimedOut, waited);
	}
	return true;
}

} // namespace cf_elevation
