// Task 3.4: certifried/shared/elevation.hpp, the "Restart elevated" hand-off rule E02 runs in main(), with real processes:
//   - only "<exe> --cf-wait-pid=<digits>", the same in the wide and the narrow argv, is a hand-off; any other command
//     line with the switch in it is refused (start nothing); without it nothing changes;
//   - the wait happens only for a live process of this very exe (this test spawns a copy of itself), never for another
//     program (ping.exe), this process, or a pid that does not exist; it is bounded.
// Run with --child-sleep=<ms> it is the child: it sleeps and exits.

#include <windows.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "check.hpp"
#include "elevation.hpp"

using namespace cf_elevation;

static HandoffArgs classify(std::vector<std::wstring> wide, std::vector<std::string> narrow, DWORD &pid, int &argcOut,
			    std::vector<char *> &argvOut)
{
	static std::vector<std::vector<std::string>> keep; // argv strings live as long as the test
	keep.push_back(std::move(narrow));
	argvOut.clear();
	for (auto &s : keep.back()) {
		argvOut.push_back(s.data());
	}
	argvOut.push_back(nullptr);
	argcOut = static_cast<int>(keep.back().size());
	pid = 0;
	return classifyHandoff(wide, argcOut, argvOut.data(), pid);
}

static void parse()
{
	CHECK(parseWaitPid(L"--cf-wait-pid=1234") == std::optional<DWORD>(1234));
	CHECK(parseWaitPid(L"--cf-wait-pid=4294967295") == std::optional<DWORD>(0xFFFFFFFFu));
	CHECK(!parseWaitPid(L"--cf-wait-pid=4294967296"));
	CHECK(!parseWaitPid(L"--cf-wait-pid=12345678901"));
	CHECK(!parseWaitPid(L"--cf-wait-pid="));
	CHECK(!parseWaitPid(L"--cf-wait-pid"));
	CHECK(!parseWaitPid(L"--cf-wait-pid=0"));
	CHECK(!parseWaitPid(L"--cf-wait-pid=0123"));
	CHECK(!parseWaitPid(L"--cf-wait-pid=+12"));
	CHECK(!parseWaitPid(L"--cf-wait-pid=-12"));
	CHECK(!parseWaitPid(L"--cf-wait-pid= 12"));
	CHECK(!parseWaitPid(L"--cf-wait-pid=12 "));
	CHECK(!parseWaitPid(L"--cf-wait-pid=1a"));
	CHECK(!parseWaitPid(L"--CF-WAIT-PID=12"));
	CHECK(!parseWaitPid(L"--cf-wait-pid=\u0661\u0662")); // Arabic-Indic digits are not ASCII digits
	CHECK(!parseWaitPid(L"--cf-wait-pid=\uFF11\uFF12")); // nor are full-width ones (best-fit ANSI would read "12")
	CHECK(handoffArgument(4321) == L"--cf-wait-pid=4321");
	CHECK(parseWaitPid(handoffArgument(4321)) == std::optional<DWORD>(4321));
}

static void shapes()
{
	DWORD pid = 0;
	int argc = 0;
	std::vector<char *> argv;
	// No switch: nothing changes.
	CHECK(classify({L"app.exe", L"--multi"}, {"app.exe", "--multi"}, pid, argc, argv) == HandoffArgs::None);
	CHECK(argc == 2);
	CHECK(classify({L"app.exe"}, {"app.exe"}, pid, argc, argv) == HandoffArgs::None);
	// The one honoured shape: taken out of argv.
	CHECK(classify({L"app.exe", L"--cf-wait-pid=4321"}, {"app.exe", "--cf-wait-pid=4321"}, pid, argc, argv) ==
	      HandoffArgs::Wait);
	CHECK(pid == 4321);
	CHECK(argc == 1 && argv[1] == nullptr);
	// Anything else with the switch: refused.
	CHECK(classify({L"app.exe", L"--cf-wait-pid=4321", L"--startstreaming"},
		       {"app.exe", "--cf-wait-pid=4321", "--startstreaming"}, pid, argc, argv) == HandoffArgs::Refuse);
	CHECK(classify({L"app.exe", L"--startstreaming", L"--cf-wait-pid=4321"},
		       {"app.exe", "--startstreaming", "--cf-wait-pid=4321"}, pid, argc, argv) == HandoffArgs::Refuse);
	CHECK(classify({L"app.exe", L"--cf-wait-pid", L"4321"}, {"app.exe", "--cf-wait-pid", "4321"}, pid, argc,
		       argv) == HandoffArgs::Refuse);
	CHECK(classify({L"app.exe", L"--cf-wait-pid=abc"}, {"app.exe", "--cf-wait-pid=abc"}, pid, argc, argv) ==
	      HandoffArgs::Refuse);
	CHECK(argc == 2); // a refused line keeps its argv (main returns 0 anyway)
	// A crafted link trying to bring the switch past D03 (rule E02 runs first).
	CHECK(classify({L"app.exe", L"--cf-link", L"certifried-studio://x", L"--cf-wait-pid=1"},
		       {"app.exe", "--cf-link", "certifried-studio://x", "--cf-wait-pid=1"}, pid, argc,
		       argv) == HandoffArgs::Refuse);
	// Wide and narrow must agree: the narrow (best-fit ANSI) argv read full-width digits as ASCII.
	CHECK(classify({L"app.exe", L"--cf-wait-pid=\uFF11\uFF12"}, {"app.exe", "--cf-wait-pid=12"}, pid, argc, argv) ==
	      HandoffArgs::Refuse);
	CHECK(classify({L"app.exe", L"--cf-wait-pid=12"}, {"app.exe", "--cf-wait-pid=13"}, pid, argc, argv) ==
	      HandoffArgs::Refuse);
	// The switch in only one of them still counts as mentioned (and the shapes differ): refused.
	CHECK(classify({L"app.exe", L"x"}, {"app.exe", "--cf-wait-pid=12"}, pid, argc, argv) == HandoffArgs::Refuse);
	CHECK(classify({L"app.exe", L"--cf-wait-pid=12"}, {"app.exe", "x"}, pid, argc, argv) == HandoffArgs::Refuse);
}

static PROCESS_INFORMATION spawn(const std::wstring &cmd)
{
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi{};
	std::wstring line = cmd;
	if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
			    &pi)) {
		pi = {};
	}
	return pi;
}

static void closeChild(PROCESS_INFORMATION &pi)
{
	if (pi.hProcess) {
		WaitForSingleObject(pi.hProcess, 10000);
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
	}
	pi = {};
}

static double msSince(std::chrono::steady_clock::time_point t0)
{
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

static void waits()
{
	const std::wstring self = ownExePath();
	CHECK(!self.empty());

	// A copy of this exe that sleeps 1.5 s: waited for until it exits.
	PROCESS_INFORMATION child = spawn(L"\"" + self + L"\" --child-sleep=1500");
	CHECK(child.hProcess != nullptr);
	auto t0 = std::chrono::steady_clock::now();
	CHECK(waitForHandoff(child.dwProcessId, 10000) == HandoffWait::Exited);
	const double waited = msSince(t0);
	CHECK(waited >= 1000 && waited < 9000);
	closeChild(child);

	// Bounded: a copy that outlives the timeout.
	child = spawn(L"\"" + self + L"\" --child-sleep=3000");
	CHECK(child.hProcess != nullptr);
	t0 = std::chrono::steady_clock::now();
	CHECK(waitForHandoff(child.dwProcessId, 300) == HandoffWait::TimedOut);
	CHECK(msSince(t0) < 2500);
	closeChild(child);

	// Another program: no wait at all.
	wchar_t sys[MAX_PATH] = {};
	GetSystemDirectoryW(sys, MAX_PATH);
	PROCESS_INFORMATION ping = spawn(L"\"" + std::wstring(sys) + L"\\PING.EXE\" -n 4 127.0.0.1");
	CHECK(ping.hProcess != nullptr);
	t0 = std::chrono::steady_clock::now();
	CHECK(waitForHandoff(ping.dwProcessId, 10000) == HandoffWait::NotOurs);
	CHECK(msSince(t0) < 1000);
	closeChild(ping);

	// This process, pid 0, a pid that is gone.
	CHECK(waitForHandoff(GetCurrentProcessId(), 10000) == HandoffWait::NotOurs);
	CHECK(waitForHandoff(0, 10000) == HandoffWait::NotOurs);
	child = spawn(L"\"" + self + L"\" --child-sleep=10");
	const DWORD gone = child.dwProcessId;
	closeChild(child);
	// Gone: no such process (NotOurs), or, while something still holds its process object, an exited copy of this exe
	// (Exited at once); either way no wait.
	t0 = std::chrono::steady_clock::now();
	const HandoffWait goneResult = waitForHandoff(gone, 10000);
	CHECK(goneResult == HandoffWait::NotOurs || goneResult == HandoffWait::Exited);
	CHECK(msSince(t0) < 1000);

	// The same exe through its 8.3 short path still counts as the same exe.
	std::vector<wchar_t> shortBuf(32768);
	const DWORD n = GetShortPathNameW(self.c_str(), shortBuf.data(), static_cast<DWORD>(shortBuf.size()));
	const std::wstring shortSelf = n > 0 && n < shortBuf.size() ? std::wstring(shortBuf.data(), n) : self;
	child = spawn(L"\"" + shortSelf + L"\" --child-sleep=800");
	CHECK(child.hProcess != nullptr);
	CHECK(waitForHandoff(child.dwProcessId, 10000) == HandoffWait::Exited);
	closeChild(child);
}

static int g_notified = 0;
static void countNotify()
{
	++g_notified;
}

// Review I2: when the copy that asked still runs after the wait, this copy stops (main returns 0) after its own
// notice, so OBS's "already running" box with "Launch Anyway" is never reached. Exited or not ours: it goes on, quietly.
static void timeouts()
{
	const std::wstring self = ownExePath();
	g_notified = 0;
	PROCESS_INFORMATION child = spawn(L"\"" + self + L"\" --child-sleep=3000");
	CHECK(child.hProcess != nullptr);
	HandoffWait w = HandoffWait::NotOurs;
	CHECK(!continueAfterHandoff(child.dwProcessId, 300, countNotify, &w));
	CHECK(w == HandoffWait::TimedOut);
	CHECK(g_notified == 1);
	closeChild(child);

	g_notified = 0;
	child = spawn(L"\"" + self + L"\" --child-sleep=500");
	CHECK(continueAfterHandoff(child.dwProcessId, 10000, countNotify, &w));
	CHECK(w == HandoffWait::Exited);
	CHECK(g_notified == 0);
	closeChild(child);

	wchar_t sys[MAX_PATH] = {};
	GetSystemDirectoryW(sys, MAX_PATH);
	PROCESS_INFORMATION ping = spawn(L"\"" + std::wstring(sys) + L"\\PING.EXE\" -n 3 127.0.0.1");
	CHECK(continueAfterHandoff(ping.dwProcessId, 10000, countNotify, &w));
	CHECK(w == HandoffWait::NotOurs);
	CHECK(g_notified == 0);
	closeChild(ping);
}

static void elevation()
{
	// Whatever this process is, the answer matches the token's own word.
	HANDLE token = nullptr;
	CHECK(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token));
	TOKEN_ELEVATION e{};
	DWORD size = 0;
	CHECK(GetTokenInformation(token, TokenElevation, &e, sizeof(e), &size));
	CloseHandle(token);
	CHECK(processElevated() == (e.TokenIsElevated != 0));
	// The elevation type agrees: Full only when elevated; Limited never when elevated.
	const TOKEN_ELEVATION_TYPE type = processElevationType();
	CHECK(type == TokenElevationTypeDefault || type == TokenElevationTypeFull || type == TokenElevationTypeLimited);
	CHECK(type != TokenElevationTypeFull || processElevated());
	CHECK(type != TokenElevationTypeLimited || !processElevated());
	std::printf("this test runs %s\n", processElevated() ? "elevated" : "not elevated");
}

int main(int argc, char **argv)
{
	if (argc == 2 && std::strncmp(argv[1], "--child-sleep=", 14) == 0) {
		Sleep(static_cast<DWORD>(std::strtoul(argv[1] + 14, nullptr, 10)));
		return 0;
	}
	parse();
	shapes();
	waits();
	timeouts();
	elevation();
	return CHECK_RESULT();
}
