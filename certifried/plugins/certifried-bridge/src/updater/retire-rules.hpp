#pragma once

// Retiring the older Electron "CertiFried Studio" (Task 4.3, owner decision Q4). Pure logic, no libobs, no Windows
// calls: unit tested in tests/retire-rules-test.cpp. The dialog side is updater/electron-retire.hpp.
//
// Q4: Electron Studio stays installed as a fallback until stage 5 passes; then the app offers, once, to uninstall it.
// Stage 5 acceptance comes before the owner promotes a release to stable, so the offer is shown only while the running
// version is a STABLE release: the GitHub release of exactly this version is published and not a prerelease (as the
// updater's last check saw it). A beta never shows it, and neither does a version the updater has not seen listed.
// The person answers once: "Remove" runs Electron Studio's own uninstaller with /S, "Keep" is remembered; either way
// it is never asked again.

#include "releases.hpp"
#include "version.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cf {

// What the person answered, kept in updater.json as "electronRetire".
enum class RetireAnswer {
	None,    // not asked yet, or never answered
	Kept,    // "Keep": never ask again
	Removed, // "Remove": the uninstaller was started; never ask again
};

const char *retireAnswerName(RetireAnswer a); // "" | "kept" | "removed"
RetireAnswer parseRetireAnswer(std::string_view text); // anything else is None

enum class RetireOffer {
	HiddenBeta,         // the running version is not a known stable release (a beta, or not listed)
	HiddenAnswered,     // asked before: Keep or Remove
	HiddenNotInstalled, // no usable per-user uninstaller for Electron Studio
	Show,
};

// The gate, in this order: stable first (a beta never shows it), then the answer, then whether it is installed.
RetireOffer retireOffer(bool runningIsStable, RetireAnswer answer, bool electronInstalled);

// Whether GitHub's release list shows this exact version, and as what: true = published as stable (not a prerelease),
// false = a prerelease, nullopt = not in the list (unknown: the caller keeps what it knew).
std::optional<bool> releasedAsStable(const std::vector<ReleaseInfo> &releases, const CfVersion &running);

// Electron Studio's per-user uninstall entry (HKCU ...\Uninstall\941b546e-d3e3-5c37-8fea-e68245ddaa46,
// electron-builder's GUID for appId com.certifried.studio). Its UninstallString is
//   "C:\Users\<name>\AppData\Local\Programs\CertiFried Studio\Uninstall CertiFried Studio.exe" /currentuser
// Returns the uninstaller's path (UTF-8) when the value is exactly that shape: a quoted absolute local path
// (<drive>:\...), at most 1024 bytes, whose file name is "Uninstall CertiFried Studio.exe" (any case), with no
// control characters, no '"' inside, no ':' after the drive, no "\\?\" or UNC prefix, no "." or ".." component, no
// trailing space or dot in a component; anything after the closing quote is ignored (the app passes its own
// arguments). Anything else gives "".
std::string electronUninstallerPath(std::string_view uninstallString);

// The entry's DisplayName is electron-builder's "<productName> <version>": "CertiFried Studio 0.2.33". Not this app's
// own entry ("CertiFried Studio (new) 33.0.3-cf.<n>").
bool isElectronStudioDisplayName(std::string_view displayName);

// The arguments the uninstaller is started with: per-user, silent (as its own QuietUninstallString).
std::vector<std::string> electronUninstallArguments();

} // namespace cf
