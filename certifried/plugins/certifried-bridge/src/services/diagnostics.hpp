#pragma once

// "Create diagnostics file" (Task 3.4, spec 10.6): a local zip the person may send to someone; nothing is uploaded.
// Help > "Create diagnostics file..." (plugin-main.cpp) collects what only the UI thread may read (the module list,
// performance_guard_latest, the engine's session token) and runs createDiagnostics() on a worker thread.
//
// The zip, on the Desktop (SHGetKnownFolderPath, so a Desktop redirected to OneDrive is used), named
// "CertiFried Studio diagnostics YYYY-MM-DD HH-MM-SS.zip" with " (2)", " (3)", ... when that name exists: created with
// CREATE_NEW, so an existing file is never overwritten; a file this run made is deleted again when writing fails.
//   README.txt                  what is inside and what was removed
//   system.txt                  app version and install, Windows version, CPU, RAM, graphics cards and their drivers
//   modules.txt                 every loaded module with the OBS version it declares, third-party ones marked
//   performance-guard.json      performance_guard_latest (facts and current findings)
//   performance-guard.txt       the "[performance-guard]" lines of the newest OBS log (facts, stats, notices)
//   logs/obs/<name>             the newest 3 OBS logs (<config root>\logs\YYYY-MM-DD HH-MM-SS.txt)
//   logs/studio-engine/<name>   the newest 3 studio-engine logs (<config root>\logs\studio-engine-YYYY-MM-DD.log)
//   crashes/<name>              the newest 3 crash reports (<config root>\crashes\Crash *.txt)
//   veyra.txt                   final review m5: the bridge's Veyra state (certifried_veyra_info: no port, no token)
//                               and where headless.log is
//   logs/veyra/headless.log     the end of headless Veyra's log (<Veyra install>\runtime_local\user-data-2.0.0), at
//                               most kMaxDiagnosticsVeyraLogBytes
// Each file is at most kMaxFileBytes (its end is kept). Every text passes through cf::scrub (services/scrub.hpp) with:
// the obs-websocket password (its config.json), the engine's token, the profiles' stream keys and service passwords
// (basic\profiles\*\service.json), and every value of Studio's secrets.json, decrypted only to be matched (DPAPI as
// studio-engine stores them, or Studio's local AES-GCM key) and then wiped; the privacy-guard words of Studio's settings
// (tools.privacy.words). The Windows profile folder becomes %USERPROFILE%. Nothing is logged about any of these values,
// and nothing is written anywhere but the zip.

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace cf {

inline constexpr size_t kDiagnosticsLogsEach = 3;
inline constexpr size_t kMaxDiagnosticsFileBytes = 8 * 1024 * 1024;
inline constexpr size_t kMaxDiagnosticsVeyraLogBytes = 2 * 1024 * 1024;

struct DiagnosticsInput {
	std::filesystem::path configRoot;
	std::filesystem::path outDir; // the Desktop
	std::string appVersion;
	bool allUsersInstall = false;
	bool elevated = false;
	bool portable = false;
	std::string moduleList;                // modules.txt (UI thread: obs_enum_modules)
	std::string guardJson;                 // performance_guard_latest, or ""
	std::vector<std::string> extraSecrets; // known in memory only (the engine's and Veyra's session tokens)
	std::string veyraState;                // certifried_veyra_info's JSON (no port or token), or "" (no bridge host)
	std::filesystem::path veyraLog;        // headless.log of the chosen Veyra install, or empty
	std::wstring profileDir;               // %USERPROFILE%
};

struct DiagnosticsResult {
	bool ok = false;
	std::filesystem::path file;
	std::string error; // one plain sentence when !ok
	std::vector<std::string> entries;
};

// Worker thread. cancel (optional) is checked between files.
DiagnosticsResult createDiagnostics(const DiagnosticsInput &in, const std::atomic<bool> *cancel = nullptr);

// The Desktop folder (redirection respected); empty when Windows cannot say.
std::filesystem::path desktopFolder();

// "CertiFried Studio diagnostics YYYY-MM-DD HH-MM-SS.zip", n > 1: "... HH-MM-SS (n).zip".
std::wstring diagnosticsFileName(const SYSTEMTIME &localTime, int n);

// The values the scrub needs, read from disk (exposed for the unit test). Each list is capped; nothing is logged.
//   Studio's secrets.json: every value, decrypted (scheme "dpapi" or an untagged string: CryptUnprotectData, as
//   studio-engine's dpapi.js; scheme "local": AES-256-GCM, iv 12 + tag 16 + ciphertext, key <studio>\local-key.bin).
std::vector<std::string> readStudioSecrets(const std::filesystem::path &studioDir);
//   Studio's settings.json tools.privacy.words (strings only).
std::vector<std::string> readPrivacyWords(const std::filesystem::path &studioDir);
//   obs-websocket's server_password; every profile's service.json settings key / password / bearer_token.
std::vector<std::string> readConfigSecrets(const std::filesystem::path &configRoot);

// Overwrites every string's bytes (decrypted values must not linger longer than needed).
void wipeSecrets(std::vector<std::string> &secrets);

} // namespace cf
