// shell.runScript end to end (Task 2.10b): the line from cf::scriptCommandLine, started as host-shell.cpp starts it
// (Windows' own cmd.exe, CREATE_NO_WINDOW), runs a batch file whose path and arguments hold cmd's metacharacters. The
// script must receive every argument exactly as quoted, and none of them may run as a command (no marker file appears).
// Windows only; a temporary folder under %TEMP%, removed afterwards.
#include "check.hpp"
#include "engine/shell-rules.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string readAll(const fs::path &p)
{
	std::ifstream in(p, std::ios::binary);
	std::stringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

// Runs the batch file through cmd as shell.runScript does; the exit code, or -1.
long runScript(const std::wstring &bat, const std::vector<std::wstring> &args, const std::wstring &cwd)
{
	wchar_t sys[MAX_PATH];
	const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
	if (n == 0 || n >= MAX_PATH) {
		return -1;
	}
	const std::wstring cmdExe = std::wstring(sys, n) + L"\\cmd.exe";
	std::wstring line = cf::scriptCommandLine(cmdExe, bat, args);
	std::vector<wchar_t> buf(line.begin(), line.end());
	buf.push_back(L'\0');
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESHOWWINDOW;
	si.wShowWindow = SW_HIDE;
	PROCESS_INFORMATION pi{};
	if (!CreateProcessW(cmdExe.c_str(), buf.data(), nullptr, nullptr, FALSE,
			    CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | CREATE_UNICODE_ENVIRONMENT |
				    CREATE_DEFAULT_ERROR_MODE,
			    nullptr, cwd.c_str(), &si, &pi)) {
		return -1;
	}
	const DWORD waited = WaitForSingleObject(pi.hProcess, 20000);
	DWORD code = 0;
	GetExitCodeProcess(pi.hProcess, &code);
	if (waited != WAIT_OBJECT_0) {
		TerminateProcess(pi.hProcess, 1);
	}
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return waited == WAIT_OBJECT_0 ? static_cast<long>(code) : -1;
}

} // namespace

int main()
{
	const fs::path dir =
		fs::temp_directory_path() / (L"cf-runscript-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
					     std::to_wstring(GetTickCount64()) + L" a&b (c)");
	fs::create_directories(dir);
	const fs::path bat = dir / L"echo args (x)&y.bat";
	{
		std::ofstream out(bat, std::ios::binary);
		out << "@echo off\r\n"
		       "echo all=[%*]> \"%~dp0args.txt\"\r\n"
		       "echo 1=[%1]>> \"%~dp0args.txt\"\r\n"
		       "echo 2=[%2]>> \"%~dp0args.txt\"\r\n"
		       "echo 3=[%3]>> \"%~dp0args.txt\"\r\n"
		       "echo 9=[%9]>> \"%~dp0args.txt\"\r\n"
		       "echo \"cd=[%cd%]\">> \"%~dp0args.txt\"\r\n"; // quoted: the folder holds & ( )
	}
	const std::vector<std::wstring> args{L"live",
					     L"a b",
					     L"a&echo pwned>pwned1.txt",
					     L"x|echo pwned>pwned2.txt",
					     L"(z)",
					     L"^w^",
					     L"!PATH!",
					     L"C:\\dir\\",
					     L"<in>&echo pwned>pwned3.txt",
					     L""};
	CHECK(cf::checkRunScript(bat.wstring(), args, dir.wstring()).empty());
	CHECK(runScript(bat.wstring(), args, dir.wstring()) == 0);

	const std::string got = readAll(dir / L"args.txt");
	std::printf("%s", got.c_str());
	const std::string cd = dir.string();
	// Fix round 1: an argument is quoted only when it must be, so %1 is "live" as typed (as Electron Studio passed it)
	CHECK(got.find("all=[live \"a b\" \"a&echo pwned>pwned1.txt\" \"x|echo pwned>pwned2.txt\" \"(z)\" "
		       "\"^w^\" \"!PATH!\" C:\\dir\\ \"<in>&echo pwned>pwned3.txt\" \"\"]\r\n") != std::string::npos);
	CHECK(got.find("1=[live]\r\n") != std::string::npos);
	CHECK(got.find("2=[\"a b\"]\r\n") != std::string::npos);
	CHECK(got.find("3=[\"a&echo pwned>pwned1.txt\"]\r\n") != std::string::npos);
	CHECK(got.find("9=[\"<in>&echo pwned>pwned3.txt\"]\r\n") != std::string::npos);
	CHECK(got.find("\"cd=[" + cd + "]\"\r\n") != std::string::npos); // the given folder
	// nothing an argument held ran as a command
	for (const wchar_t *marker : {L"pwned1.txt", L"pwned2.txt", L"pwned3.txt"}) {
		CHECK(!fs::exists(dir / marker));
	}

	std::error_code ec;
	fs::remove_all(dir, ec);
	return CHECK_RESULT();
}
