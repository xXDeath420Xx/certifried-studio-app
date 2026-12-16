#pragma once

// The names the wake listener (certifried-wake.exe, certifried/wake) and the app's bridge (its voice switch,
// certifried-bridge src/wake/) must agree on (wake-to-open design A). Header-only constants, no includes, so both use
// the very same text; pinned by the bridge's tests/wake-config-test.cpp and the listener's
// tests/listener-rules-test.cpp. The installer (Task 6) spells the same names in Inno Setup.

namespace cf_wake_names {

// The switch: this value under HKCU\<kRunKey> (present = on; data = the listener's quoted path).
inline constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr wchar_t kRunValue[] = L"CertiFried Studio wake";
// The listener in the app folder: its own folder under bin\64bit, with its DLLs (sherpa-onnx-c-api.dll, onnxruntime.dll),
// wake-model\ and wake-licenses\ beside it, so none of them sits next to certifried-studio.exe (ruling R17). The app
// it opens is kStudioFromListener, relative to the listener's folder (that is, <app>\bin\64bit\certifried-studio.exe).
inline constexpr wchar_t kListenerInApp[] = L"bin\\64bit\\wake\\certifried-wake.exe";
inline constexpr wchar_t kStudioFromListener[] = L"..\\certifried-studio.exe";
// The listener's hidden window (WM_CLOSE = quit) and the mutex it holds while it runs (one per Windows session).
inline constexpr wchar_t kWindowClass[] = L"CertiFriedWake";
inline constexpr wchar_t kMutex[] = L"Local\\CertiFriedStudio-Wake";
// Held by Setup while it installs an update (certifried/installer/update-guard.iss, build rule U01): the listener
// treats it as "a Studio runs" (the mic is closed, nothing is opened).
inline constexpr wchar_t kUpdateMutex[] = L"Local\\CertiFriedStudioApp-UpdateInstalling";
// %LOCALAPPDATA%\<kDataFolder>\wake.json (written by the app, read by the listener) and \logs\wake.log (the listener's).
inline constexpr wchar_t kDataFolder[] = L"CertiFried Studio App";
inline constexpr wchar_t kWakeJson[] = L"wake.json";
inline constexpr wchar_t kLogFolder[] = L"logs";
inline constexpr wchar_t kLogFile[] = L"wake.log";

} // namespace cf_wake_names
