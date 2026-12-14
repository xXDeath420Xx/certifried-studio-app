#pragma once

// "Is this file inside that folder" for Windows paths (Task 3.4), header-only, no Qt, no libobs. Shared by the
// performance guard's plugins view (third-party = not shipped with the app, isBundledModule), the bridge's diagnostics
// module list and the bridge's updater (a per-machine install lives inside Program Files), so all three compare paths
// the same way:
// '/' and '\' alike, \\?\ prefixes dropped, case-insensitive (ordinal, as NTFS compares names), and with a trailing
// separator, so "...\CertiFried Studio App2\x.dll" is not inside "...\CertiFried Studio App".

#include <windows.h>

#include <algorithm>
#include <string>
#include <vector>

namespace cf_paths {

// '/' -> '\', a leading \\?\ (or \\?\UNC\) dropped, trailing separators removed (a drive root keeps its "X:\").
inline std::wstring normalizePath(const std::wstring &path)
{
	std::wstring p = path;
	std::replace(p.begin(), p.end(), L'/', L'\\');
	if (p.rfind(L"\\\\?\\UNC\\", 0) == 0) {
		p = L"\\\\" + p.substr(8);
	} else if (p.rfind(L"\\\\?\\", 0) == 0) {
		p = p.substr(4);
	}
	while (p.size() > 3 && p.back() == L'\\') {
		p.pop_back();
	}
	if (p.size() == 2 && p[1] == L':') {
		p += L'\\';
	}
	return p;
}

// "X:\..." or "\\server\share...".
inline bool isAbsolutePath(const std::wstring &p)
{
	return (p.size() >= 3 && p[1] == L':' && p[2] == L'\\') || (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\');
}

// True when path is inside dir (not dir itself). An empty or relative dir contains nothing.
inline bool isUnderDir(const std::wstring &path, const std::wstring &dir)
{
	std::wstring d = normalizePath(dir);
	if (d.empty() || !isAbsolutePath(d)) {
		return false;
	}
	if (d.back() != L'\\') {
		d += L'\\';
	}
	const std::wstring p = normalizePath(path);
	if (p.size() <= d.size()) {
		return false;
	}
	return CompareStringOrdinal(p.c_str(), static_cast<int>(d.size()), d.c_str(), static_cast<int>(d.size()),
				    TRUE) == CSTR_EQUAL;
}

// path made absolute: libobs gives module paths relative to the exe folder ("../../obs-plugins/64bit/x.dll"), so a
// relative path is joined to base and ".." / "." are resolved (GetFullPathNameW, no file access). An absolute path is
// only normalised. Empty when it cannot be resolved.
inline std::wstring absoluteFrom(const std::wstring &path, const std::wstring &base)
{
	if (path.empty()) {
		return {};
	}
	std::wstring p = normalizePath(path);
	if (!isAbsolutePath(p)) {
		const std::wstring b = normalizePath(base);
		if (b.empty() || !isAbsolutePath(b)) {
			return {};
		}
		p = (b.back() == L'\\' ? b : b + L'\\') + p;
	}
	std::vector<wchar_t> buf(32768);
	const DWORD n = GetFullPathNameW(p.c_str(), static_cast<DWORD>(buf.size()), buf.data(), nullptr);
	if (n == 0 || n >= buf.size()) {
		return {};
	}
	std::wstring full(buf.data(), n);
	// 8.3 short names (C:\Users\RUNNER~1\...: a process started from a short working folder gets short module paths)
	// in their long form, so they compare with the app folder; a file that does not exist keeps its form.
	std::vector<wchar_t> longBuf(32768);
	const DWORD ln = GetLongPathNameW(full.c_str(), longBuf.data(), static_cast<DWORD>(longBuf.size()));
	if (ln > 0 && ln < longBuf.size()) {
		full.assign(longBuf.data(), ln);
	}
	return normalizePath(full);
}

// True when both name the same folder or file (same rules, no trailing-separator difference).
inline bool samePath(const std::wstring &a, const std::wstring &b)
{
	const std::wstring x = normalizePath(a), y = normalizePath(b);
	return !x.empty() && CompareStringOrdinal(x.c_str(), static_cast<int>(x.size()), y.c_str(),
						  static_cast<int>(y.size()), TRUE) == CSTR_EQUAL;
}

// The app's own modules in <app>\obs-plugins\64bit (Task 5.4 added the Veyra source).
inline const std::vector<std::wstring> &bundledOwnModules()
{
	static const std::vector<std::wstring> names = {L"certifried-bridge.dll", L"performance-guard.dll",
							L"veyra-source.dll"};
	return names;
}

// Task 4.4a: a module the app ships (the package's), as opposed to a third-party one. Shipped are every core module
// (<app>\core\<name>\, the official zip's: libobs loads only the names on its compiled list from there) and the app's
// own in <app>\obs-plugins\64bit (bundledOwnModules). Everything else is third-party: <app>\plugins\ (where a
// portable copy loads plugins from, and where the first-run wizard copies OBS Studio's plugins for it),
// C:\ProgramData\obs-studio\plugins, any other DLL in <app>\obs-plugins\64bit, and any other folder. `full` is an
// absolute path (absoluteFrom); an empty or relative appDir ships nothing.
inline bool isBundledModule(const std::wstring &full, const std::wstring &appDir)
{
	std::wstring app = normalizePath(appDir);
	if (app.empty() || !isAbsolutePath(app)) {
		return false;
	}
	if (app.back() != L'\\') {
		app += L'\\';
	}
	if (isUnderDir(full, app + L"core")) {
		return true;
	}
	for (const std::wstring &own : bundledOwnModules()) {
		if (samePath(full, app + L"obs-plugins\\64bit\\" + own)) {
			return true;
		}
	}
	return false;
}

} // namespace cf_paths
