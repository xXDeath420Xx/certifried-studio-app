#pragma once

// Final review m9: the smoke test's vendors and switches (CF_SMOKE=1: certifried-smoke, certifried-guard-smoke,
// certifried-veyra-smoke and CF_SMOKE_VEYRA_SESSION) are honoured only in a test copy of the app: CF_SMOKE=1 AND the
// file certifried-smoke-test.txt next to the running exe (<app>\bin\64bit). The CI smoke and exit-stress harnesses
// write that file into their own scratch copy of the package; the installer and the portable zip never carry it
// (certifried-studio.iss excludes it, make-portable.mjs refuses a package that has it). So a person who sets CF_SMOKE=1
// and turns on "Allow other devices" never exposes requests such as launch or secrets to the network. Header-only and
// Windows-only, shared by the bridge, the performance guard and the Veyra source. No Qt.

#include <windows.h>

#include <string>

namespace cf {

inline constexpr const wchar_t *kSmokeMarkerName = L"certifried-smoke-test.txt";

// The rule: both, never one alone.
inline bool smokeGate(bool envOn, bool markerPresent)
{
	return envOn && markerPresent;
}

// <folder of exePath>\certifried-smoke-test.txt; empty when exePath has no folder.
inline std::wstring smokeMarkerPath(const std::wstring &exePath)
{
	const size_t slash = exePath.find_last_of(L"\\/");
	if (slash == std::wstring::npos) {
		return {};
	}
	return exePath.substr(0, slash + 1) + kSmokeMarkerName;
}

// The marker is a regular file next to this process's exe.
inline bool smokeMarkerPresent()
{
	std::wstring exe(32768, L'\0');
	const DWORD n = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
	if (n == 0 || n >= exe.size()) {
		return false;
	}
	exe.resize(n);
	const std::wstring marker = smokeMarkerPath(exe);
	if (marker.empty()) {
		return false;
	}
	const DWORD attrs = GetFileAttributesW(marker.c_str());
	return attrs != INVALID_FILE_ATTRIBUTES &&
	       (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0;
}

// CF_SMOKE is exactly "1".
inline bool smokeEnvOn()
{
	wchar_t value[4] = {};
	const DWORD n = GetEnvironmentVariableW(L"CF_SMOKE", value, 4);
	return n == 1 && value[0] == L'1';
}

// The smoke test's switches are on. Evaluated at each call (cheap; callers ask once at load).
inline bool smokeAllowed()
{
	return smokeGate(smokeEnvOn(), smokeMarkerPresent());
}

} // namespace cf
