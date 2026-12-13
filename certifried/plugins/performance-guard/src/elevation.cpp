#include "elevation.hpp"

// The hand-off rule shared with the frontend (rules E01/E02); by its relative path, as this file's own header has the
// same name.
#include "../../../shared/elevation.hpp"

#include <obs-module.h>
#include <util/bmem.h>

#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

namespace cf::guard {

namespace {

constexpr DWORD kLogReadBytes = 1024 * 1024;

std::atomic<bool> g_restartPending{false};

bool isLogName(const std::wstring &n)
{
	// "YYYY-MM-DD HH-MM-SS.txt"
	if (n.size() != 23 || n.compare(19, 4, L".txt") != 0) {
		return false;
	}
	for (size_t i = 0; i < 19; ++i) {
		const wchar_t c = n[i];
		const bool ok = (i == 4 || i == 7 || i == 13 || i == 16) ? c == L'-'
				: i == 10                                ? c == L' '
									 : (c >= L'0' && c <= L'9');
		if (!ok) {
			return false;
		}
	}
	return true;
}

ULONGLONG fileTimeValue(const FILETIME &ft)
{
	return (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

std::string readHead(const std::filesystem::path &file, DWORD maxBytes)
{
	HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		return {};
	}
	std::string out(maxBytes, '\0');
	DWORD got = 0;
	if (!ReadFile(h, out.data(), maxBytes, &got, nullptr)) {
		got = 0;
	}
	CloseHandle(h);
	out.resize(got);
	return out;
}

} // namespace

std::filesystem::path guardConfigRoot()
{
	char *raw = obs_module_config_path("");
	if (!raw) {
		return {};
	}
	std::string s(raw);
	bfree(raw);
	while (!s.empty() && (s.back() == '/' || s.back() == '\\')) {
		s.pop_back();
	}
	if (s.empty()) {
		return {};
	}
	// <root>/plugin_config/performance-guard -> <root>; made absolute while the working directory is still the exe
	// folder (portable mode's "../../config"), as the bridge does.
	std::error_code ec;
	std::filesystem::path root = std::filesystem::u8path(s).parent_path().parent_path();
	root = std::filesystem::weakly_canonical(std::filesystem::absolute(root, ec), ec);
	return ec ? std::filesystem::path() : root;
}

GpuPriority readGpuPriority(const std::filesystem::path &logsDir)
{
	FILETIME created{}, exited{}, kernel{}, user{};
	if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
		return GpuPriority::Absent;
	}
	// Ten seconds of slack: the log is made right after the process starts, and file times are coarse.
	const ULONGLONG since =
		fileTimeValue(created) - std::min<ULONGLONG>(fileTimeValue(created), 10ULL * 10000000ULL);
	std::error_code ec;
	std::wstring best;
	size_t seen = 0;
	for (std::filesystem::directory_iterator it(logsDir, ec), end; !ec && it != end && seen < 4096;
	     it.increment(ec), ++seen) {
		const std::wstring name = it->path().filename().wstring();
		if (!isLogName(name) || name <= best) {
			continue;
		}
		WIN32_FILE_ATTRIBUTE_DATA data{};
		if (!GetFileAttributesExW(it->path().c_str(), GetFileExInfoStandard, &data) ||
		    (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fileTimeValue(data.ftLastWriteTime) < since) {
			continue;
		}
		best = name;
	}
	if (best.empty()) {
		return GpuPriority::Absent;
	}
	return gpuPriorityFromLog(readHead(logsDir / best, kLogReadBytes));
}

const char *elevationExplanation()
{
	return "Frames were late to render while CertiFried Studio could not raise its graphics priority. Windows only "
	       "lets a program raise it when the program runs as administrator, so a game can take the graphics card "
	       "from the stream. \"Restart elevated\" closes CertiFried Studio and starts it again as administrator: "
	       "Windows asks you each time, and nothing is set up to skip that question. You can also install "
	       "CertiFried Studio for all users (Program Files) with its Setup.";
}

bool restartElevated(HWND parent, std::function<void(std::function<void()>)> post, std::function<void(DWORD)> done)
{
	bool expected = false;
	if (!g_restartPending.compare_exchange_strong(expected, true)) {
		return false;
	}
	const std::wstring exe = cf_elevation::ownExePath();
	const std::wstring args = cf_elevation::handoffArgument(GetCurrentProcessId());
	try {
		// The module is pinned for the process lifetime (plugin-main.cpp), so a detached worker never runs into
		// unloaded code, however long Windows keeps its prompt up.
		std::thread([parent, exe, args, post = std::move(post), done = std::move(done)]() {
			DWORD error = ERROR_SUCCESS;
			try {
				const HRESULT co =
					CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
				if (exe.empty()) {
					error = ERROR_FILE_NOT_FOUND;
				} else {
					const std::wstring dir = std::filesystem::path(exe).parent_path().wstring();
					SHELLEXECUTEINFOW sei{};
					sei.cbSize = sizeof(sei);
					sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
					sei.hwnd = parent;
					sei.lpVerb = L"runas";
					sei.lpFile = exe.c_str();
					sei.lpParameters = args.c_str();
					sei.lpDirectory = dir.c_str();
					sei.nShow = SW_SHOWNORMAL;
					if (ShellExecuteExW(&sei)) {
						if (sei.hProcess) {
							CloseHandle(sei.hProcess);
						}
					} else {
						error = GetLastError();
						if (error == ERROR_SUCCESS) {
							error = ERROR_GEN_FAILURE;
						}
					}
				}
				if (SUCCEEDED(co)) {
					CoUninitialize();
				}
			} catch (...) {
				error = ERROR_GEN_FAILURE;
			}
			g_restartPending.store(false);
			try {
				post([done, error]() { done(error); });
			} catch (...) {
			}
		}).detach();
	} catch (...) {
		g_restartPending.store(false);
		return false;
	}
	return true;
}

std::string restartErrorText(DWORD error)
{
	if (error == ERROR_CANCELLED) {
		return "Windows asked for permission and the answer was no, so CertiFried Studio keeps running as it is.";
	}
	return "Windows could not start CertiFried Studio as administrator (error " + std::to_string(error) +
	       "), so CertiFried Studio keeps running as it is.";
}

} // namespace cf::guard
