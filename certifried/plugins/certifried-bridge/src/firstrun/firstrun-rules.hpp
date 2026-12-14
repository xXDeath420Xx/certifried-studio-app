#pragma once

// The first-run wizard's pure rules (Task 4.1, spec 10.3 and 10.4): no libobs, no Qt, no file access. The wizard
// (wizard.hpp) and its pages use them; unit tested in tests/firstrun-rules-test.cpp.
//
// Everything that comes from outside this process is untrusted here: file names from OBS Studio's program folder, the
// text of copied ini and JSON files, the performance guard's recommendation and studio-engine's import reply. Each
// parser checks types, caps sizes and counts, and refuses what it does not expect.

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cf::firstrun {

// ---- What is brought over from stock OBS Studio (certifried/shared/obs-import-list.h; the installer's
// CopyObsSettings reads the same header).

std::vector<std::string> splitList(std::string_view list); // "a|b" -> {"a", "b"}; empty items dropped
std::vector<std::string> obsImportDirs();                  // basic, plugin_config, scripts
std::vector<std::string> obsImportFiles();                 // global.ini, user.ini
std::vector<std::string> browserCacheDirs();               // /XD names inside plugin_config\obs-browser

// robocopy's command-line arguments for one tree, as the installer's RoboCopyTree builds them: all subfolders, links and
// junctions skipped (/XJ), no retries, quiet; then /XD with each name or path quoted. Paths must not end with a
// backslash (inside quotes it would escape the quote); callers pass folder paths without one.
std::wstring robocopyArgs(const std::wstring &src, const std::wstring &dst, const std::vector<std::wstring> &excludeDirs);

// ---- Scripts (the installer's PointScriptsAtCopy, ruling R29 d)

struct ScriptPoint {
	std::string text;  // the collection with its script paths pointed at the copy
	int changed = 0;   // paths changed
	int leftAlone = 0; // script paths ("path": "...lua"/".py") that point somewhere else: left as they are
};
// Line by line, every exact (case-sensitive) occurrence of oldPrefix is replaced by newPrefix; a line without one that
// still holds a script path counts in leftAlone. Line endings and every other byte are kept.
ScriptPoint pointScriptsAtCopy(std::string_view collectionJson, std::string_view oldPrefix, std::string_view newPrefix);
// "\"" + dir with forward slashes + "/scripts/", UTF-8: the text OBS saves right after a script path's opening quote.
std::string scriptsPrefix(const std::wstring &dir);
std::string toForwardSlashes(const std::wstring &path); // UTF-8
// The installer's IsScriptPathLine: a "path": "..." value ending in .lua" or .py" (any case).
bool isScriptPathLine(std::string_view line);

// ---- Third-party plugins in stock OBS Studio's program folder (spec 10.4)

constexpr std::size_t kMaxPlugins = 64; // offered at most; the rest are not listed

struct ListedEntry {
	std::wstring name;
	bool directory = false;
};
// The plugins of an obs-plugins\64bit listing: the stems of its .dll files (any case), sorted and without duplicates
// (case-insensitive). Folders and other files are not plugins.
std::vector<std::wstring> dllStems(const std::vector<ListedEntry> &listing);

struct PluginCandidate {
	std::wstring name;    // <name>.dll in obs-plugins\64bit
	bool module = false;  // the DLL exports obs_module_load (peExportsSymbol)
	bool hasData = false; // data\obs-plugins\<name>\ exists
};
enum class PluginVerdict {
	Offer,        // offered for copying
	FirstParty,   // OBS's own module (the app ships its own copy)
	AlreadyThere, // the target already has an entry of that name (never written over)
	NotAModule,   // a helper DLL, not an OBS plugin
	BadName,      // not usable as a folder name
	TooMany,      // beyond kMaxPlugins
};
struct PluginChoice {
	std::wstring name;
	PluginVerdict verdict = PluginVerdict::BadName;
	bool hasData = false;
};
// One choice per candidate, in the same order. firstParty: names of OBS's own modules (the app's obs-plugins\64bit and
// core\ names); knownFirstPartyModules() is added. target: the plugin folder's listing (C:\ProgramData\obs-studio\plugins,
// or a portable app's plugins\). Names compare case-insensitively.
std::vector<PluginChoice> classifyPlugins(const std::vector<PluginCandidate> &stock,
					  const std::vector<std::wstring> &firstParty,
					  const std::vector<ListedEntry> &target);
// Modules that shipped with OBS Studio in older versions, in obs-plugins\64bit (the app's own folder has the current
// ones).
const std::vector<std::wstring> &knownFirstPartyModules();
// A plugin, profile or folder name that is safe as one path component: 1..64 (plugins) or 1..255 (folders)
// characters, none of \ / : * ? " < > | or control characters, not "." or "..", no trailing dot or space, and not a
// Windows device name (CON, PRN, AUX, NUL, COM1-9, LPT1-9, also with an extension).
bool safePluginName(std::wstring_view name);
bool safeFolderName(std::wstring_view name);

// Revised ruling (Task 4.1): first as this user. A plugin folder this user cannot write (C:\ProgramData\obs-studio\plugins
// made by an administrator's installer) gets the offer of ONE elevated helper that only copies files (the person clicks
// "Copy plugins (Windows will ask for permission)"; the app itself is never elevated). Declined or failed: the list and
// the manual steps. canElevate is false in CI's accept-all run, which can never answer a Windows prompt.
enum class PluginCopyMode {
	Nothing, // nothing (more) to offer
	Copy,    // the folder can be written by this user: copy at Finish
	Elevate, // it cannot: offer the elevated helper
	Manual,  // show the list and the manual steps
};
PluginCopyMode pluginCopyMode(std::size_t offered, bool targetWritable, bool canElevate);
enum class ElevatedCopy {
	Copied,   // every plugin is in the plugin folder
	Partial,  // some are
	Declined, // the person said no to Windows' prompt (or it could not be shown)
	Failed,   // nothing was copied
};
// What the page offers after the helper: nothing more when it copied everything, else the manual steps (for the ones
// still missing).
PluginCopyMode afterElevatedCopy(ElevatedCopy outcome);
// What the page and the summary say after the helper: the plugins copied, then for the ones still missing why (Windows'
// permission not given, or the copy failed) and the manual steps.
std::vector<std::string> elevatedCopyLines(ElevatedCopy outcome, const std::vector<std::wstring> &copied,
					   const std::vector<std::wstring> &missing, const std::wstring &stockDir,
					   const std::wstring &target);
// The helper's command line (robocopy.exe's arguments): the staging folder, made as this user, into the plugin folder,
// both quoted; only files that are not there yet (/XC /XN /XO), so nothing in the plugin folder is ever overwritten.
std::wstring elevatedCopyArgs(const std::wstring &staging, const std::wstring &target);
// Where a copied plugin's DLL goes: <target>\<name>\bin\64bit (C:\ProgramData\obs-studio\plugins, the folder stock OBS
// and the installed app both read), or <target>\<name> for a portable app's own plugins\ folder.
std::wstring pluginBinaryDir(const std::wstring &target, const std::wstring &name, bool portable);
// Plain steps to copy the plugins by hand (UTF-8, one paragraph per plugin).
std::string manualPluginSteps(const std::vector<std::wstring> &names, const std::wstring &stockDir,
			      const std::wstring &target, bool portable);

// ---- Is a DLL an OBS module? Its export table names `symbol` (obs_module_load).

// Reads `size` bytes at `offset` of the file into `out`; false when it cannot (also past the end).
using ReadAt = std::function<bool(std::uint64_t offset, void *out, std::size_t size)>;
// A bounded reader of PE32 and PE32+ export tables: at most 64 sections and 65536 names, names of at most 256 bytes;
// every offset is checked against the file size. Anything malformed is false.
bool peExportsSymbol(const ReadAt &read, std::uint64_t fileSize, std::string_view symbol);

// ---- A profile's basic.ini text (spec 10.3)

// The value of `key` in `[section]` (exact names; the value trimmed of spaces and tabs). A UTF-8 BOM, CR, comments
// (; or #) and lines that are not key=value are ignored; the first occurrence wins.
std::optional<std::string> iniValue(std::string_view text, std::string_view section, std::string_view key);

// The text with `key=value` set in `[section]`: the first such key in the section is replaced in place; a missing key is
// added after the section's last line; a missing section is appended. A UTF-8 BOM and the text's line ending (CRLF or
// LF) are kept. Section and key match exactly, as OBS's own config files do.
std::string iniSet(std::string_view text, std::string_view section, std::string_view key, std::string_view value);

struct IniKey {
	std::string section, key;
	bool operator==(const IniKey &o) const { return section == o.section && key == o.key; }
};
// When the profile records to plain MP4, the key to set to kHybridMp4: [SimpleOutput] RecFormat2 in Simple output mode
// (the default), [AdvOut] RecFormat2 in Advanced mode with the standard recording (RecType missing or "Standard"; a
// custom FFmpeg output cannot record hybrid MP4). The format is RecFormat2, or the older RecFormat when RecFormat2 is
// missing (OBS moves it to RecFormat2 when it loads the profile). No format: OBS 33's default, hybrid MP4, applies.
std::optional<IniKey> plainMp4RecordingKey(std::string_view basicIni);
constexpr const char *kHybridMp4 = "hybrid_mp4";
bool advancedOutputMode(std::string_view basicIni); // [Output] Mode=Advanced

// [Basic] ProfileDir of user.ini (OBS 31 and later), else of global.ini (older OBS): the folder under basic\profiles of
// the profile OBS loads. nullopt when missing or not a safe folder name.
std::optional<std::string> currentProfileDir(std::string_view userIni, std::string_view globalIni);

// ---- "Best settings for this PC": the performance guard's recommendation (proc performance_guard_recommend, Task 3.1)

struct TierRecommendation {
	int tier = 1;
	std::string encoder; // the guard's stable id: nvenc_h264, amf_h264, qsv_h264, x264, ...
	std::uint32_t canvasW = 0, canvasH = 0, outputW = 0, outputH = 0, fps = 0;
	std::string filter; // bicubic | lanczos
	std::uint32_t bitrateKbps = 0;
	std::vector<std::string> reasons; // plain sentences, at most 16 of at most 400 bytes
};
// {"tier":1-4,"encoder":"<known id>","canvas":[w,h],"output":[w,h],"fps":30|60,"downscaleFilter":"bicubic"|"lanczos",
//  "bitrateKbps":500-100000,"reasons":[...]} with sizes 320..7680 x 240..4320. Input over 64 KiB is refused.
std::optional<TierRecommendation> parseRecommendation(std::string_view json);

struct ConfigChange {
	std::string section, key, value;
};

// ---- The canvas and output the tier sets (controller ruling, Task 4.4a)

struct VideoSize {
	std::uint32_t w = 0, h = 0;
	bool operator==(const VideoSize &o) const { return w == o.w && h == o.h; }
};
// [Video] BaseCX and BaseCY of a profile's basic.ini (its canvas): both whole numbers in 2..16384, else nullopt.
std::optional<VideoSize> profileCanvas(std::string_view basicIni);
// `box` scaled down into `limit` with its aspect ratio kept (never up), both sides even and at least 2: the output for a
// canvas that is larger than the tier's output; a canvas that fits already is its own output.
VideoSize fitInto(VideoSize canvas, VideoSize limit);

struct TierVideo {
	bool setCanvas = false; // [Video] BaseCX/BaseCY
	VideoSize canvas;
	bool setOutput = false; // [Video] OutputCX/OutputCY and ScaleType
	VideoSize output;
};
// What Apply writes for the canvas and the output:
//   - a fresh profile (made by this first run, profileKeepsCanvas false): the tier's canvas and output, as before;
//   - a profile that keeps its canvas (imported from OBS Studio, here or by Setup, or one the person already uses when
//     the wizard runs again from the Tools menu): its scenes are never rescaled; the output is the tier's output
//     fitted into that canvas (fitInto: never larger than the canvas, aspect kept). shrinkCanvas (the tier page's
//     checkbox, offerShrinkCanvas) sets the tier's canvas and output instead;
//   - such a profile with no canvas of its own (profile is nullopt) gets neither: OBS gives it the screen's size when
//     it loads it, as it would have.
TierVideo tierVideo(const TierRecommendation &r, bool keepCanvas, const std::optional<VideoSize> &profile,
		    bool shrinkCanvas);
// The tier page offers "Also shrink the canvas" only for a profile that keeps its canvas when that canvas is wider or
// taller than the tier's.
bool offerShrinkCanvas(const TierRecommendation &r, bool keepCanvas, const std::optional<VideoSize> &profile);
// OBS's Simple output mode encoder name of a guard encoder id ("nvenc", "amd", "qsv", "x264"); nullptr when it has none.
const char *simpleEncoderName(std::string_view encoderId);
// Advanced output mode: OBS encoder type ids of a guard encoder id, the preferred first (the wizard takes the first one
// this app has registered).
std::vector<std::string> advancedEncoderIds(std::string_view encoderId);
// The profile changes for Apply: the canvas and output as `video` says (tierVideo), the frame rate, and the stream
// encoder and bitrate. Simple mode: [SimpleOutput] StreamEncoder and VBitrate. Advanced mode: [AdvOut] Encoder (when
// advancedEncoderId is not empty); its bitrate lives in streamEncoder.json (withStreamBitrate).
std::vector<ConfigChange> tierChanges(const TierRecommendation &r, const TierVideo &video, bool advanced,
				      const std::string &advancedEncoderId);
// The profile's streamEncoder.json (Advanced mode) with "bitrate" set; an empty file counts as {}. nullopt when the text
// is not a JSON object (it is then left alone).
std::optional<std::string> withStreamBitrate(std::string_view streamEncoderJson, std::uint32_t kbps);

// ---- Final review m4: Tools > CertiFried Studio > "Run the first-run wizard again..." is off while an output runs
// (stream, recording, replay buffer, virtual camera) or a stream is being prepared, and says why.
struct WizardMenuItem {
	bool enabled = true;
	std::string text;
};
WizardMenuItem wizardMenuItem(bool outputsBusy);

// ---- Backups of the config root before the imports (spec 10.7): <yyyy-mm-dd_hhnnss>-before-first-run, the installer's
// names, pruned to the newest 5 of the version and first-run backups together (ruling R13: one keep-5 set with the
// installer's). Milestone backups (Studio's import, the Veyra switch-over, ...) are never pruned (final review I5).

constexpr const char *kBackupSuffix = "first-run";
constexpr std::size_t kKeepBackups = 5;
std::string backupStamp(const std::tm &local); // yyyy-mm-dd_hhnnss
// <stamp>-before-first-run, or -2, -3, ... when that name is taken.
std::string backupName(const std::string &stamp, const std::vector<std::string> &existing);
// The installer's IsBackupName: <yyyy-mm-dd_hhnnss>-before-<something>, no path separators.
bool isBackupName(std::string_view name);
// Final review I5: the backups keep-5 pruning may delete (the installer's IsPrunableBackupName): a backup name whose part
// after "-before-" is a version (<x.y.z>-cf.<n>, the installer's) or first-run (this wizard's), each with an optional
// -<n>. Any other milestone backup (-before-studio-import, -before-veyra-source, ...) is never pruned: it is the
// restore point of a one-time change and stays until the person deletes it.
bool isPrunableBackupName(std::string_view name);
// The prunable backup names to delete so that the newest `keep` of them remain (milestone backups and names that are
// not backups are never listed and do not count). Name order is age order.
std::vector<std::string> backupsToPrune(std::vector<std::string> names, std::size_t keep);

// ---- "Bring over CertiFried Studio": studio-engine's import.electron reply (Task 2.4's import)

struct StudioImport {
	bool ran = false;   // this engine start ran an attempt
	std::string state;  // none | pending | done | failed | "" (no marker)
	std::string reason; // no-electron | existing-settings | electron-gone | ""
	std::vector<std::string> imported, skipped, failed, notices;
	std::string summary; // Studio's own Recent activity line ("Studio brought over your settings ..."), or ""
};
// Type-checked: strings and string lists only (at most 64 items of at most 300 bytes); nullopt when not an object or a
// field has the wrong type.
std::optional<StudioImport> parseStudioImport(const nlohmann::json &reply);
// What the page shows, in plain words.
std::vector<std::string> studioImportLines(const StudioImport &s);

// ---- The wizard's state on disk (<config root>\plugin_config\certifried-bridge\first-run.json)

// What happens when the app closes (after OBS saved its own settings), then OBS's own restart: the copy of OBS Studio's
// settings, and the changes to the profile the app then loads (the copied one, or the app's own). Kept on disk until it
// is done, so a crash before the close does not lose it: it then happens at the next close.
struct PendingPlan {
	bool copySettings = false; // CF_OBS_IMPORT_DIRS/FILES from OBS Studio's settings folder
	bool applyTier = false;    // "Best settings for this PC": Apply (never without this explicit choice)
	bool hybridMp4 = false;    // "Recordings": switch a plain MP4 recording to hybrid MP4
	std::optional<TierRecommendation> recommendation; // required when applyTier
	// Task 4.4a (tierVideo): the profile Apply changes keeps its canvas (profileKeepsCanvas), and the person ticked
	// "Also shrink the canvas". Missing in first-run.json: keeps it, not ticked.
	bool keepCanvas = true;
	bool shrinkCanvas = false;
};
struct NextStart {
	std::optional<PendingPlan> pending; // still to do at a close
	bool browserPending = false;        // copy OBS Studio's browser dock profile at the next start, before the browser runs
	std::vector<std::string> lines;     // the summary shown once (at most 64 lines of at most 8000 bytes)
};
std::string nextStartJson(const NextStart &n);
// {"v":1, "pending": null | {...}, "browserPending": bool, "lines": [...]}; anything else (also a plan with applyTier and
// no valid recommendation, or keepCanvas / shrinkCanvas that are not booleans) is nullopt.
std::optional<NextStart> parseNextStart(std::string_view json);

// ---- When the wizard opens (fix round 1, controller ruling C1)

enum class WizardMode {
	None,           // not by itself (the Tools menu "Run the first-run wizard again" still opens it, as Full)
	Full,           // OBS's own first run (rule F01): every page
	AfterSetupCopy, // Setup copied OBS Studio's settings, so OBS saw no first run: once, without the OBS settings copy
};
// obsFirstRun: rule F01 asked (cf_first_run); setupCopiedObs: <config root>\plugin_config\certifried-bridge\
// setup-copied-obs (the installer's CopyObsSettings writes it); done: ...\first-run.done (the wizard finished or was
// closed once for this config root).
WizardMode firstRunWizardMode(bool obsFirstRun, bool setupCopiedObs, bool done);
// Fix round 2: Finish restarts the app (OBS's own restart, rule F02) in every mode when something needs loading again:
// a plan to apply at the close (OBS Studio's settings, the tier, hybrid MP4), or plugins copied in this wizard (they
// load at the next start). Nothing of that: no restart.
bool planNeedsClose(const PendingPlan &plan);
// Task 4.4a fix round 1 (controller ruling): only a profile made by this first run is fresh (gets the tier's canvas):
// OBS's own first run (Full, not from the Tools menu) with no OBS Studio copy now and no Setup copy before. A profile
// copied from OBS Studio, the one Setup copied, and a profile the person already uses when the wizard runs again from
// the Tools menu keep their canvas.
bool profileKeepsCanvas(WizardMode mode, bool fromMenu, bool copySettings, bool setupCopiedObs);
bool restartAfterFinish(const PendingPlan &plan, std::size_t pluginsCopied);
// A plan found at a start never reached the close of the session that made it (it crashed, was ended, or the power
// went): it is dropped, never applied at a later close over what the person made since, and the summary says so and how
// to run the wizard again. browserPending is cleared too (nothing was copied).
NextStart dropUnfinishedPlan(NextStart n);

// UTF-8 <-> UTF-16 for paths and names (invalid input gives an empty string).
std::string toUtf8(std::wstring_view s);
std::wstring fromUtf8(std::string_view s);

} // namespace cf::firstrun
