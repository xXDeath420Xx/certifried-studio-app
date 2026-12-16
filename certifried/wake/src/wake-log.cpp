#include "wake-log.hpp"

#include "../../shared/wake-names.hpp"

#include <windows.h>
#include <shlobj.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace cfwake {

namespace fs = std::filesystem;

namespace {

std::mutex g_lock;
fs::path g_file;
bool g_stderr = false;
HANDLE g_handle = INVALID_HANDLE_VALUE;

void closeFile()
{
	if (g_handle != INVALID_HANDLE_VALUE) {
		CloseHandle(g_handle);
		g_handle = INVALID_HANDLE_VALUE;
	}
}

// Appends; others may read (and rename, so the app's diagnostics can collect it) while it is open.
bool openFile()
{
	if (g_handle != INVALID_HANDLE_VALUE) {
		return true;
	}
	if (g_file.empty()) {
		return false;
	}
	std::error_code ec;
	fs::create_directories(g_file.parent_path(), ec);
	g_handle = CreateFileW(g_file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			       nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	return g_handle != INVALID_HANDLE_VALUE;
}

void rotateIfFull()
{
	LARGE_INTEGER size{};
	if (g_handle == INVALID_HANDLE_VALUE || !GetFileSizeEx(g_handle, &size) ||
	    static_cast<unsigned long long>(size.QuadPart) < kLogRotateBytes) {
		return;
	}
	closeFile();
	fs::path previous = g_file;
	previous += L".1";
	MoveFileExW(g_file.c_str(), previous.c_str(), MOVEFILE_REPLACE_EXISTING);
	openFile(); // a fresh file (or, if the move failed, the same one, still appended to)
}

} // namespace

void logTo(const fs::path &file, bool alsoStderr)
{
	std::lock_guard<std::mutex> lock(g_lock);
	closeFile();
	g_file = file;
	g_stderr = alsoStderr;
}

void logLine(const char *format, ...)
{
	char text[1024];
	va_list args;
	va_start(args, format);
	const int n = std::vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	if (n < 0) {
		return;
	}
	SYSTEMTIME t{};
	GetLocalTime(&t);
	char line[1100];
	const int len = std::snprintf(line, sizeof(line), "%04u-%02u-%02u %02u:%02u:%02u.%03u %s\r\n", t.wYear,
				      t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, text);
	if (len <= 0) {
		return;
	}
	const DWORD bytes = static_cast<DWORD>(len < static_cast<int>(sizeof(line)) ? len : sizeof(line) - 1);

	std::lock_guard<std::mutex> lock(g_lock);
	if (g_stderr) {
		std::fprintf(stderr, "%s\n", text);
		std::fflush(stderr);
	}
	if (openFile()) {
		DWORD written = 0;
		WriteFile(g_handle, line, bytes, &written, nullptr);
		rotateIfFull();
	}
}

fs::path dataFolder()
{
	PWSTR local = nullptr;
	fs::path folder;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &local)) && local) {
		folder = fs::path(local) / cf_wake_names::kDataFolder;
	}
	CoTaskMemFree(local);
	return folder;
}

std::string toUtf8(const std::wstring &w)
{
	if (w.empty()) {
		return {};
	}
	const int n =
		WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
	if (n <= 0) {
		return {};
	}
	std::string s(static_cast<std::size_t>(n), '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
	return s;
}

std::wstring toWide(const std::string &s)
{
	if (s.empty()) {
		return {};
	}
	const int n =
		MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
	if (n <= 0) {
		return {};
	}
	std::wstring w(static_cast<std::size_t>(n), L'\0');
	MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), w.data(), n);
	return w;
}

} // namespace cfwake
