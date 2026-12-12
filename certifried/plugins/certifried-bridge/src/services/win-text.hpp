#pragma once

// UTF-8 <-> UTF-16 for the Windows calls of the native services (Task 2.8). Strict: invalid input is refused (false or
// ""), never replaced. Windows only.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>

namespace cf {

inline bool toWide(const std::string &in, std::wstring &out)
{
	out.clear();
	if (in.empty()) {
		return true;
	}
	if (in.size() > 64 * 1024) {
		return false;
	}
	const int n =
		MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in.data(), static_cast<int>(in.size()), nullptr, 0);
	if (n <= 0) {
		return false;
	}
	out.resize(static_cast<std::size_t>(n));
	return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in.data(), static_cast<int>(in.size()), out.data(),
				   n) == n;
}

inline std::string toUtf8(const std::wstring &in)
{
	if (in.empty() || in.size() > 64 * 1024) {
		return std::string();
	}
	const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, in.data(), static_cast<int>(in.size()),
					  nullptr, 0, nullptr, nullptr);
	if (n <= 0) {
		return std::string();
	}
	std::string out(static_cast<std::size_t>(n), '\0');
	return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, in.data(), static_cast<int>(in.size()), out.data(), n,
				   nullptr, nullptr) == n
		       ? out
		       : std::string();
}

} // namespace cf
