#pragma once

// Removing the older Electron "CertiFried Studio" (Task 4.3, owner decision Q4): the Windows side of the offer in the
// updates dialog. When to offer it is retire-rules.hpp (unit tested); this file reads Electron Studio's own per-user
// uninstall entry and starts its uninstaller. Nothing here runs unless the person clicked "Remove".
//
// Electron Studio is a per-user electron-builder (NSIS) install. Its uninstall entry is
//   HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\941b546e-d3e3-5c37-8fea-e68245ddaa46
// (electron-builder's GUID for appId com.certifried.studio), DisplayName "CertiFried Studio <version>", UninstallString
// "<folder>\Uninstall CertiFried Studio.exe" /currentuser. Its uninstaller keeps %APPDATA%\CertiFried Studio
// (deleteAppDataOnUninstall: false in its package.json). The app itself never writes there.
//
// Qt UI thread only.

#include <string>

namespace cf {

// The uninstaller of Electron Studio's per-user install: the entry's DisplayName is Electron Studio's, its
// UninstallString has the shape retire-rules.hpp electronUninstallerPath accepts, and the file exists. "" otherwise
// (not installed, a portable copy only, or an entry that does not look right).
std::wstring findElectronUninstaller();

enum class RetireStart {
	Started,      // the uninstaller runs (silently, in the background)
	Running,      // Electron Studio runs: nothing was started; the person quits it from its tray first
	NotInstalled, // no usable uninstall entry any more: nothing to do
	Failed,       // Windows could not start the uninstaller
};

// "Remove" was clicked: refuses while Electron Studio runs (rule M01's check, certifried/shared/app-exclusion.hpp),
// reads the entry again, and starts its uninstaller with /currentuser /S, detached and inheriting no handles.
// Logs what it did (never more than the uninstaller's path).
RetireStart startElectronUninstall();

} // namespace cf
