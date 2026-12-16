#pragma once

// certifried-wake.exe's log and text helpers. The log is %LOCALAPPDATA%\CertiFried Studio App\logs\wake.log, rotated
// at 1 MB (the full file becomes wake.log.1, replacing the one before). It never holds audio, and never words heard
// beyond "heard the open phrase". --file runs log to stderr only and never touch the file. Any thread.

#include <filesystem>
#include <string>

namespace cfwake {

inline constexpr unsigned long long kLogRotateBytes = 1024 * 1024;

// Where log lines go: the file (empty path = none) and, when `alsoStderr`, the console too (--file, --dry-run).
void logTo(const std::filesystem::path &file, bool alsoStderr);

// One line, printf-style, UTF-8; the time is added in front.
void logLine(const char *format, ...);

// %LOCALAPPDATA%\CertiFried Studio App (empty when Windows gives no local app data folder).
std::filesystem::path dataFolder();

std::string toUtf8(const std::wstring &w);
std::wstring toWide(const std::string &s);

} // namespace cfwake
