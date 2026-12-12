#pragma once

// app.setLoginItem {openAtLogin} (Task 2.8): Studio's "Start with Windows" (main.js setLoginItem ->
// app.setLoginItemSettings). On: HKCU\Software\Microsoft\Windows\CurrentVersion\Run value CertiFriedStudioApp =
// "<exe>" --minimize-to-tray (the app starts in the tray, Studio with it). Off: that value is removed (missing is
// fine). Nothing else under Run is read or written; Electron Studio's own value is its own. Runs on the Qt thread
// (two registry calls).

#include "engine/host-methods.hpp"

#include <string>

namespace cf {

inline constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

// Writes or removes the value under HKCU\<runKey>. "" on success, else what went wrong.
std::string setLoginItem(const std::wstring &runKey, const std::wstring &exe, bool open);

// app.setLoginItem on `methods`, for the app's exe.
void addLoginItemMethods(HostMethods &methods, std::wstring exe, std::wstring runKey = kRunKey);

} // namespace cf
