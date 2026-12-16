#pragma once

// The names the wake listener (certifried-wake.exe, certifried/wake) and the app's bridge (its voice switch,
// certifried-bridge src/wake/) must agree on (wake-to-open design A). Header-only constants, no includes, so both use
// the very same text; pinned by the bridge's tests/wake-config-test.cpp and the listener's
// tests/listener-rules-test.cpp. The installer (Task 6) spells the same names in Inno Setup.

namespace cf_wake_names {

// The switch: this value under HKCU\<kRunKey> (present = on; data = the listener's quoted path).
inline constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr wchar_t kRunValue[] = L"CertiFried Studio wake";
// The listener's hidden window (WM_CLOSE = quit) and the mutex it holds while it runs (one per Windows session).
inline constexpr wchar_t kWindowClass[] = L"CertiFriedWake";
inline constexpr wchar_t kMutex[] = L"Local\\CertiFriedStudio-Wake";
// %LOCALAPPDATA%\<kDataFolder>\wake.json (written by the app, read by the listener) and \logs\wake.log (the listener's).
inline constexpr wchar_t kDataFolder[] = L"CertiFried Studio App";
inline constexpr wchar_t kWakeJson[] = L"wake.json";
inline constexpr wchar_t kLogFolder[] = L"logs";
inline constexpr wchar_t kLogFile[] = L"wake.log";

} // namespace cf_wake_names
