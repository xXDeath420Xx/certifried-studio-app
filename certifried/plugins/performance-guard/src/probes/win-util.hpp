#pragma once

// Small UTF-16/UTF-8 conversions for the probes (Task 3.2). Invalid input gives an empty string, never a best-fit
// ANSI guess.

#include <string>
#include <string_view>

#include <windows.h>

namespace cf::guard {

// UTF-16 to UTF-8, reading at most maxChars characters (stops at the first NUL).
inline std::string narrow(const wchar_t *s, size_t maxChars)
{
	if (!s) {
		return {};
	}
	size_t n = 0;
	while (n < maxChars && s[n] != L'\0') {
		++n;
	}
	if (n == 0) {
		return {};
	}
	const int len = WideCharToMultiByte(CP_UTF8, 0, s, static_cast<int>(n), nullptr, 0, nullptr, nullptr);
	if (len <= 0) {
		return {};
	}
	std::string out(static_cast<size_t>(len), '\0');
	WideCharToMultiByte(CP_UTF8, 0, s, static_cast<int>(n), out.data(), len, nullptr, nullptr);
	return out;
}

inline std::string narrow(std::wstring_view s)
{
	return narrow(std::wstring(s).c_str(), s.size());
}

// UTF-8 to UTF-16; empty for invalid UTF-8 or input longer than maxBytes.
inline std::wstring widen(std::string_view s, size_t maxBytes = 32767 * 3)
{
	if (s.empty() || s.size() > maxBytes) {
		return {};
	}
	const int len =
		MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
	if (len <= 0) {
		return {};
	}
	std::wstring out(static_cast<size_t>(len), L'\0');
	MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), len);
	return out;
}

} // namespace cf::guard
