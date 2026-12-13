#pragma once

// The plugins view (Task 3.4, spec 10.4). OBS also loads plugins made for stock OBS (C:\ProgramData\obs-studio\plugins
// and the legacy paths, and a portable copy's <app>\plugins), and a plugin built for another OBS version can crash the
// app. The view lists every loaded module the app does not ship (third-party: cf_paths::isBundledModule, Task 4.4a),
// with the OBS version it declares (its obs_module_ver()), and flags the ones the last 3 crash logs in
// <config root>\crashes name (core/plugin-rules.hpp crashLogModules). It is a dialog (Tools > Performance guard >
// Third-party plugins..., and the dock's "Show plugins"); the dock shows a short summary. Read-only: nothing is
// disabled, moved or removed. Qt UI thread only (obs_enum_modules).

#include <QDialog>

#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace cf::guard {

struct PluginEntry {
	std::string file;    // e.g. obs-ndi.dll
	std::string name;    // the module's own display name, or ""
	std::string path;    // its file, as libobs loaded it
	std::string version; // the OBS version it declares, "major.minor.patch" or "unknown"
	bool inCrashLog = false;
};

// The app folder: <app>\bin\64bit\certifried-studio.exe -> <app>. Empty when Windows cannot say.
std::wstring appFolder();

// The modules the newest 3 crash logs in crashesDir name (lower case). Each log is read up to 2 MiB. Any thread.
std::set<std::string> recentCrashModules(const std::filesystem::path &crashesDir);

// Every loaded module the app in appDir does not ship (moduleIsThirdParty), sorted by file name; at most 512.
std::vector<PluginEntry> thirdPartyModules(const std::wstring &appDir, const std::set<std::string> &crashModules);

// The modal-less dialog; one at a time (a second call raises the open one).
void showPluginsDialog(QWidget *parent, const std::vector<PluginEntry> &plugins);

} // namespace cf::guard
