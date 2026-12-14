// startDetachedNoInherit (Task 3.5): the installer must not inherit the app's handles (obs-websocket's sockets held
// by Setup kept the app from exiting, and Setup waited for the app). An inheritable pipe stands in for those handles:
// once this process closes its own write end, the pipe reads as broken only if the child holds no copy of it.

#include "check.hpp"
#include "updater/detached-start.hpp"

#include <QString>
#include <QStringList>

#include <windows.h>

namespace {

// A child that runs for a few seconds and touches nothing: ping to the loopback address.
bool startChild(qint64 *pid)
{
	wchar_t sys[MAX_PATH] = {};
	const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
	if (n == 0 || n >= MAX_PATH) {
		return false;
	}
	const QString ping = QString::fromWCharArray(sys) + QStringLiteral("\\PING.EXE");
	return cf::startDetachedNoInherit(ping,
					  {QStringLiteral("-n"), QStringLiteral("4"), QStringLiteral("127.0.0.1")},
					  QString::fromWCharArray(sys), pid);
}

void waitForExit(qint64 pid)
{
	HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
	if (h) {
		WaitForSingleObject(h, 15000);
		CloseHandle(h);
	}
}

} // namespace

int main()
{
	// Final review m8: the modifier also drops STARTF_USESTDHANDLES and the standard handles, keeping other flags.
	{
		STARTUPINFOW si{};
		si.cb = sizeof(si);
		si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
		si.hStdInput = reinterpret_cast<HANDLE>(0x40);
		si.hStdOutput = reinterpret_cast<HANDLE>(0x44);
		si.hStdError = reinterpret_cast<HANDLE>(0x48);
		QProcess::CreateProcessArguments a{};
		a.inheritHandles = true;
		a.startupInfo = &si;
		cf::applyNoInherit(&a);
		CHECK(!a.inheritHandles);
		CHECK((si.dwFlags & STARTF_USESTDHANDLES) == 0);
		CHECK((si.dwFlags & STARTF_USESHOWWINDOW) != 0);
		CHECK(si.hStdInput == nullptr && si.hStdOutput == nullptr && si.hStdError == nullptr);
		cf::applyNoInherit(nullptr); // harmless
	}

	SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE}; // inheritable, like asio's sockets
	HANDLE readEnd = nullptr;
	HANDLE writeEnd = nullptr;
	CHECK(CreatePipe(&readEnd, &writeEnd, &sa, 0));

	qint64 pid = -1;
	const bool started = startChild(&pid);
	CHECK(started);
	CHECK(pid > 0);

	// Our only write handle goes away; a child that inherited one keeps the pipe open.
	CloseHandle(writeEnd);
	DWORD avail = 0;
	const BOOL peek = PeekNamedPipe(readEnd, nullptr, 0, nullptr, &avail, nullptr);
	const DWORD err = peek ? 0 : GetLastError();
	CHECK(!peek); // the child holds no copy of the write end
	CHECK(err == ERROR_BROKEN_PIPE);

	if (started && pid > 0) {
		waitForExit(pid); // the child ends by itself; never killed
	}
	CloseHandle(readEnd);

	// A program that does not exist: false and pid -1.
	qint64 badPid = 0;
	CHECK(!cf::startDetachedNoInherit(QStringLiteral("C:\\cf-no-such-dir\\no-such.exe"), {}, QString(), &badPid));
	CHECK(badPid == -1);

	return CHECK_RESULT();
}
