// Task 4.1: the first-run wizard's file work (src/firstrun/import-files.hpp) on made-up folders in %TEMP% (never a real
// OBS Studio or CertiFried Studio folder): the backup before any import (excludes, browser caches, keep 5), the copy of
// OBS Studio's settings with the installer's lists and script path rule (the source byte-identical afterwards), the
// browser profile without caches, a plugin copy into a plugins folder (never over an existing one), and the plan the app
// applies when it closes (hybrid MP4, the tier's settings in the profile it then loads).

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "firstrun/firstrun-rules.hpp"
#include "firstrun/import-files.hpp"

#pragma comment(lib, "bcrypt.lib")

namespace fs = std::filesystem;
using namespace cf::firstrun;

namespace {

std::wstring randomName()
{
	unsigned char b[8];
	BCryptGenRandom(nullptr, b, sizeof(b), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	wchar_t out[17];
	for (int i = 0; i < 8; ++i) {
		swprintf(out + i * 2, 3, L"%02x", b[i]);
	}
	return out;
}

void writeFile(const fs::path &p, const std::string &content)
{
	fs::create_directories(p.parent_path());
	std::ofstream f(p, std::ios::binary);
	f << content;
}

std::string readFile(const fs::path &p)
{
	std::ifstream f(p, std::ios::binary);
	std::stringstream s;
	s << f.rdbuf();
	return s.str();
}

// Relative path -> content, for every file under root.
std::map<std::wstring, std::string> snapshot(const fs::path &root)
{
	std::map<std::wstring, std::string> out;
	for (const auto &e : fs::recursive_directory_iterator(root)) {
		if (e.is_regular_file()) {
			out[fs::relative(e.path(), root).wstring()] = readFile(e.path());
		}
	}
	return out;
}

// The synthetic PE image of firstrun-rules-test.cpp: one export, obs_module_load.
std::string modulePe()
{
	std::string b(0x600, '\0');
	auto u16 = [&](size_t at, uint16_t v) { std::memcpy(&b[at], &v, 2); };
	auto u32 = [&](size_t at, uint32_t v) { std::memcpy(&b[at], &v, 4); };
	b[0] = 'M';
	b[1] = 'Z';
	u32(0x3C, 0x80);
	b[0x80] = 'P';
	b[0x81] = 'E';
	u16(0x84 + 2, 1);
	u16(0x84 + 16, 240);
	const size_t opt = 0x84 + 20;
	u16(opt, 0x20B);
	u32(opt + 108, 16);
	u32(opt + 112, 0x1000);
	u32(opt + 116, 0x100);
	const size_t sec = opt + 240;
	u32(sec + 8, 0x200);
	u32(sec + 12, 0x1000);
	u32(sec + 16, 0x200);
	u32(sec + 20, 0x400);
	u32(0x400 + 24, 1);
	u32(0x400 + 32, 0x1040);
	u32(0x440, 0x1060);
	std::memcpy(&b[0x460], "obs_module_load", 16);
	return b;
}

std::string fwd(const fs::path &p)
{
	return toForwardSlashes(p.wstring());
}

} // namespace

int main()
{
	const fs::path base = fs::temp_directory_path() / (L"cf-firstrun-test-" + randomName());
	const fs::path stock = base / L"obs-studio";       // stands for %APPDATA%\obs-studio (only read)
	const fs::path root = base / L"certifried-studio-app"; // stands for the app's config root
	const fs::path prog = base / L"Program Files" / L"obs-studio";
	fs::create_directories(base);

	// ---- the stock OBS Studio settings
	writeFile(stock / L"basic" / L"scenes" / L"Fixture.json", "{\"name\":\"Fixture\"}");
	const std::string scripts = "{\n    \"modules\": {\n        \"scripts-tool\": [\n"
				    "            {\n                \"path\": \"" + fwd(stock) + "/scripts/fixture.lua\"\n            },\n"
				    "            {\n                \"path\": \"C:/Program Files/obs-studio/x.lua\"\n            }\n"
				    "        ]\n    },\n    \"name\": \"Scripts \xE2\x9C\x93\"\n}";
	writeFile(stock / L"basic" / L"scenes" / L"Scripts.json", scripts);
	writeFile(stock / L"basic" / L"profiles" / L"Main" / L"basic.ini",
		  "[General]\r\nName=Main\r\n\r\n[Output]\r\nMode=Simple\r\n\r\n[SimpleOutput]\r\nRecFormat2=mp4\r\nVBitrate=2500\r\n\r\n"
		  "[Video]\r\nBaseCX=2560\r\nBaseCY=1440\r\nOutputCX=2560\r\nOutputCY=1440\r\n");
	writeFile(stock / L"global.ini", "[General]\r\nLastVersion=1\r\n");
	writeFile(stock / L"user.ini", "[General]\r\nFirstRun=true\r\n[Basic]\r\nProfile=Main\r\nProfileDir=Main\r\n");
	writeFile(stock / L"scripts" / L"fixture.lua", "-- fixture\n");
	writeFile(stock / L"plugin_config" / L"some-plugin" / L"settings.json", "{\"a\":1}");
	writeFile(stock / L"plugin_config" / L"obs-browser" / L"Default" / L"Cache" / L"Cache_Data" / L"data_0", "cache");
	writeFile(stock / L"plugin_config" / L"obs-browser" / L"Default" / L"Local Storage" / L"leveldb" / L"000003.log",
		  "local storage");
	const auto stockBefore = snapshot(stock);

	// ---- the app's config root after OBS's first start
	writeFile(root / L"user.ini", "[General]\r\nFirstRun=true\r\n[Basic]\r\nProfile=Untitled\r\nProfileDir=Untitled\r\n");
	writeFile(root / L"global.ini", "[General]\r\nLastVersion=2\r\n");
	writeFile(root / L"basic" / L"profiles" / L"Untitled" / L"basic.ini", "[Output]\r\nMode=Advanced\r\n");
	writeFile(root / L"basic" / L"scenes" / L"OwnOnly.json", "{\"path\": \"" + fwd(stock) + "/scripts/fixture.lua\"}");
	writeFile(root / L"studio" / L"settings.json", "{}");
	writeFile(root / L"studio" / L"voice" / L"models" / L"ggml.bin", "model");
	writeFile(root / L"studio" / L"voice" / L"cuda-12.4" / L"x.dll", "cuda");
	writeFile(root / L"studio" / L"logs" / L"x.log", "log");
	writeFile(root / L"logs" / L"app.txt", "log");
	writeFile(root / L"plugin_config" / L"obs-browser" / L"Default" / L"GPUCache" / L"data_0", "cache");
	writeFile(root / L"plugin_config" / L"obs-browser" / L"Default" / L"Network" / L"Cookies", "cookies");
	// Older backups: five prunable ones (versions, first-run) and two milestone ones. After the new one, the newest five
	// prunable ones remain (ruling R13), and the milestone backups stay whatever their age (final review I5).
	for (const char *old : {"2026-01-01_000000-before-33.0.3-cf.1", "2026-01-02_000000-before-studio-import",
				"2026-01-03_000000-before-first-run", "2026-01-04_000000-before-33.0.3-cf.2",
				"2026-01-05_000000-before-33.0.3-cf.3", "2026-01-06_000000-before-33.0.3-cf.4",
				"2025-12-31_000000-before-veyra-source"}) {
		writeFile(root / L"backups" / fs::u8path(old) / L"user.ini", "old");
	}
	writeFile(root / L"backups" / L"not-a-backup" / L"keep.txt", "keep");

	// ---- 1. the backup before any import
	std::tm now{};
	now.tm_year = 126;
	now.tm_mon = 11;
	now.tm_mday = 13;
	now.tm_hour = 10;
	now.tm_min = 20;
	now.tm_sec = 30;
	const BackupResult b = backupConfigRoot(root, now);
	CHECK(b.ok);
	CHECK(b.name == "2026-12-13_102030-before-first-run");
	const fs::path bk = root / L"backups" / fs::u8path(b.name);
	CHECK(fs::is_regular_file(bk / L"user.ini"));
	CHECK(readFile(bk / L"user.ini") == readFile(root / L"user.ini"));
	CHECK(fs::is_regular_file(bk / L"basic" / L"scenes" / L"OwnOnly.json"));
	CHECK(fs::is_regular_file(bk / L"studio" / L"settings.json"));
	CHECK(fs::is_regular_file(bk / L"plugin_config" / L"obs-browser" / L"Default" / L"Network" / L"Cookies"));
	CHECK(!fs::exists(bk / L"plugin_config" / L"obs-browser" / L"Default" / L"GPUCache"));
	CHECK(!fs::exists(bk / L"studio" / L"voice" / L"models"));
	CHECK(!fs::exists(bk / L"studio" / L"voice" / L"cuda-12.4"));
	CHECK(!fs::exists(bk / L"studio" / L"logs"));
	CHECK(!fs::exists(bk / L"logs"));
	CHECK(!fs::exists(bk / L"backups"));
	std::vector<std::string> left;
	for (const auto &e : fs::directory_iterator(root / L"backups")) {
		left.push_back(e.path().filename().u8string());
	}
	CHECK(left.size() == 8); // five prunable backups, two milestone backups and the folder that is not one
	CHECK(fs::exists(root / L"backups" / L"not-a-backup" / L"keep.txt"));
	CHECK(!fs::exists(root / L"backups" / L"2026-01-01_000000-before-33.0.3-cf.1"));
	// Final review I5: the milestone backups are kept, the oldest one too.
	CHECK(fs::is_regular_file(root / L"backups" / L"2026-01-02_000000-before-studio-import" / L"user.ini"));
	CHECK(fs::is_regular_file(root / L"backups" / L"2025-12-31_000000-before-veyra-source" / L"user.ini"));
	CHECK(fs::exists(root / L"backups" / L"2026-01-03_000000-before-first-run"));
	CHECK(b.pruned == std::vector<std::string>{"2026-01-01_000000-before-33.0.3-cf.1"});
	// A second backup in the same second gets -2.
	const BackupResult b2 = backupConfigRoot(root, now);
	CHECK(b2.ok && b2.name == "2026-12-13_102030-before-first-run-2");
	// No config root yet: nothing to back up, which is fine.
	CHECK(backupConfigRoot(base / L"nothing-here", now).ok);

	// ---- 2. the plan, applied when the app closes: copy, hybrid MP4 and the tier, on the profile the copy names
	PendingPlan plan;
	plan.copySettings = true;
	plan.applyTier = true;
	plan.hybridMp4 = true;
	plan.recommendation = parseRecommendation(
		R"({"tier":1,"encoder":"x264","canvas":[1280,720],"output":[1280,720],"fps":30,"downscaleFilter":"bicubic","bitrateKbps":3000,"reasons":[]})");
	CHECK(plan.recommendation.has_value());
	const CloseResult c = applyPlanAtClose(plan, stock, root, {"obs_x264", "ffmpeg_aac"});
	CHECK(c.copied);
	CHECK(c.browserPending);
	CHECK(!c.lines.empty());
	CHECK(readFile(root / L"basic" / L"scenes" / L"Fixture.json") == "{\"name\":\"Fixture\"}");
	CHECK(readFile(root / L"user.ini") == readFile(stock / L"user.ini"));
	CHECK(readFile(root / L"global.ini") == readFile(stock / L"global.ini"));
	CHECK(readFile(root / L"scripts" / L"fixture.lua") == "-- fixture\n");
	CHECK(readFile(root / L"plugin_config" / L"some-plugin" / L"settings.json") == "{\"a\":1}");
	// The browser profile waits for the next start (the app's own browser still runs while it closes).
	CHECK(!fs::exists(root / L"plugin_config" / L"obs-browser" / L"Default" / L"Local Storage"));
	// The installer's script path rule: the copied collection points at the copied scripts; the rest is kept.
	const std::string copiedScripts = readFile(root / L"basic" / L"scenes" / L"Scripts.json");
	CHECK(copiedScripts.find("\"" + fwd(root) + "/scripts/fixture.lua\"") != std::string::npos);
	CHECK(copiedScripts.find(fwd(stock) + "/scripts/") == std::string::npos);
	CHECK(copiedScripts.find("C:/Program Files/obs-studio/x.lua") != std::string::npos);
	CHECK(copiedScripts.find("Scripts \xE2\x9C\x93") != std::string::npos);
	// A collection only the app had is not rewritten.
	CHECK(readFile(root / L"basic" / L"scenes" / L"OwnOnly.json").find(fwd(stock)) != std::string::npos);
	// The copied profile (user.ini's ProfileDir=Main): hybrid MP4 and the tier's settings; the rest kept.
	const std::string ini = readFile(root / L"basic" / L"profiles" / L"Main" / L"basic.ini");
	CHECK(iniValue(ini, "SimpleOutput", "RecFormat2") == std::optional<std::string>("hybrid_mp4"));
	CHECK(iniValue(ini, "SimpleOutput", "StreamEncoder") == std::optional<std::string>("x264"));
	CHECK(iniValue(ini, "SimpleOutput", "VBitrate") == std::optional<std::string>("3000"));
	// Task 4.4a: the copied profile keeps its 2560x1440 canvas (its scenes are not rescaled); the output is the tier's.
	CHECK(iniValue(ini, "Video", "BaseCX") == std::optional<std::string>("2560"));
	CHECK(iniValue(ini, "Video", "BaseCY") == std::optional<std::string>("1440"));
	CHECK(iniValue(ini, "Video", "OutputCX") == std::optional<std::string>("1280"));
	CHECK(iniValue(ini, "Video", "OutputCY") == std::optional<std::string>("720"));
	CHECK(std::any_of(c.lines.begin(), c.lines.end(), [](const std::string &l) {
		return l.find("canvas stays 2560x1440") != std::string::npos && l.find("is now 1280x720") != std::string::npos;
	}));
	CHECK(iniValue(ini, "Video", "FPSCommon") == std::optional<std::string>("30"));
	CHECK(iniValue(ini, "General", "Name") == std::optional<std::string>("Main"));
	CHECK(ini.find("\r\n") != std::string::npos && ini.find("\n\n") == std::string::npos); // CRLF kept
	// OBS Studio's folder is byte-identical: only read.
	CHECK(snapshot(stock) == stockBefore);

	// ---- 3. the next start: the browser profile without its caches
	CHECK(copyBrowserProfile(stock, root));
	CHECK(readFile(root / L"plugin_config" / L"obs-browser" / L"Default" / L"Local Storage" / L"leveldb" /
		       L"000003.log") == "local storage");
	CHECK(!fs::exists(root / L"plugin_config" / L"obs-browser" / L"Default" / L"Cache"));
	CHECK(snapshot(stock) == stockBefore);

	// ---- 4. no copy: Apply goes to the app's own profile (Advanced mode: the encoder id and streamEncoder.json)
	const fs::path root2 = base / L"root2";
	writeFile(root2 / L"user.ini", "[Basic]\nProfileDir=Untitled\n");
	writeFile(root2 / L"basic" / L"profiles" / L"Untitled" / L"basic.ini", "[Output]\nMode=Advanced\n");
	writeFile(root2 / L"basic" / L"profiles" / L"Untitled" / L"streamEncoder.json", "{\"rate_control\":\"CBR\"}");
	PendingPlan own;
	own.keepCanvas = false; // the app's own fresh profile: the tier's canvas, as before
	own.applyTier = true;
	own.hybridMp4 = true; // nothing to switch: the app's own profile has no plain MP4
	own.recommendation = parseRecommendation(
		R"({"tier":3,"encoder":"nvenc_h264","canvas":[1920,1080],"output":[1920,1080],"fps":60,"downscaleFilter":"lanczos","bitrateKbps":6000,"reasons":[]})");
	const CloseResult c2 = applyPlanAtClose(own, stock, root2, {"obs_x264", "jim_nvenc", "obs_nvenc_h264_tex"});
	CHECK(!c2.copied && !c2.browserPending);
	const std::string ini2 = readFile(root2 / L"basic" / L"profiles" / L"Untitled" / L"basic.ini");
	CHECK(iniValue(ini2, "AdvOut", "Encoder") == std::optional<std::string>("obs_nvenc_h264_tex"));
	CHECK(iniValue(ini2, "Video", "ScaleType") == std::optional<std::string>("lanczos"));
	CHECK(iniValue(ini2, "Video", "BaseCX") == std::optional<std::string>("1920"));
	CHECK(iniValue(ini2, "Video", "OutputCY") == std::optional<std::string>("1080"));
	CHECK(!iniValue(ini2, "AdvOut", "RecFormat2"));
	CHECK(readFile(root2 / L"basic" / L"profiles" / L"Untitled" / L"streamEncoder.json") ==
	      "{\"bitrate\":6000,\"rate_control\":\"CBR\"}");
	// "Also shrink the canvas" on an imported 2560x1440 profile: the tier's canvas and output.
	const fs::path root3 = base / L"root3";
	writeFile(root3 / L"user.ini", "[Basic]\nProfileDir=Big\n");
	writeFile(root3 / L"basic" / L"profiles" / L"Big" / L"basic.ini", "[Video]\nBaseCX=2560\nBaseCY=1440\n");
	PendingPlan shrink = own;
	shrink.keepCanvas = true;
	shrink.shrinkCanvas = true;
	applyPlanAtClose(shrink, stock, root3, {"obs_nvenc_h264_tex"});
	const std::string ini3 = readFile(root3 / L"basic" / L"profiles" / L"Big" / L"basic.ini");
	CHECK(iniValue(ini3, "Video", "BaseCX") == std::optional<std::string>("1920"));
	CHECK(iniValue(ini3, "Video", "BaseCY") == std::optional<std::string>("1080"));
	CHECK(iniValue(ini3, "Video", "OutputCX") == std::optional<std::string>("1920"));
	// An imported profile with no canvas of its own: neither written, the rest of the tier is.
	writeFile(root3 / L"basic" / L"profiles" / L"Big" / L"basic.ini", "[General]\nName=Big\n");
	shrink.shrinkCanvas = false;
	applyPlanAtClose(shrink, stock, root3, {"obs_nvenc_h264_tex"});
	const std::string ini4 = readFile(root3 / L"basic" / L"profiles" / L"Big" / L"basic.ini");
	CHECK(!iniValue(ini4, "Video", "BaseCX") && !iniValue(ini4, "Video", "OutputCX"));
	CHECK(iniValue(ini4, "Video", "FPSCommon") == std::optional<std::string>("60"));
	// A user.ini that names an unsafe profile folder changes nothing.
	writeFile(root2 / L"user.ini", "[Basic]\nProfileDir=..\\..\\x\n");
	const CloseResult c3 = applyPlanAtClose(own, stock, root2, {"obs_x264"});
	CHECK(!c3.lines.empty());
	CHECK(readFile(root2 / L"basic" / L"profiles" / L"Untitled" / L"basic.ini") == ini2);

	// ---- 5. plugins: a copy into the plugins folder, never over one that is there
	writeFile(prog / L"obs-plugins" / L"64bit" / L"cf-fixture.dll", modulePe());
	writeFile(prog / L"obs-plugins" / L"64bit" / L"helper.dll", "not a PE file");
	writeFile(prog / L"data" / L"obs-plugins" / L"cf-fixture" / L"locale" / L"en-US.ini", "Name=\"Fixture\"");
	CHECK(isObsModuleFile(prog / L"obs-plugins" / L"64bit" / L"cf-fixture.dll"));
	CHECK(!isObsModuleFile(prog / L"obs-plugins" / L"64bit" / L"helper.dll"));
	CHECK(!isObsModuleFile(prog / L"obs-plugins" / L"64bit" / L"missing.dll"));
	const auto listing = listDirectory(prog / L"obs-plugins" / L"64bit");
	CHECK(dllStems(listing) == (std::vector<std::wstring>{L"cf-fixture", L"helper"}));
	const fs::path target = base / L"ProgramData" / L"obs-studio" / L"plugins"; // does not exist yet
	CHECK(folderWritable(target));
	CHECK(!fs::exists(target)); // the check leaves nothing behind
	CHECK(copyPlugin(prog, L"cf-fixture", target, false) == PluginCopyStatus::Copied);
	CHECK(readFile(target / L"cf-fixture" / L"bin" / L"64bit" / L"cf-fixture.dll") == modulePe());
	CHECK(readFile(target / L"cf-fixture" / L"data" / L"locale" / L"en-US.ini") == "Name=\"Fixture\"");
	CHECK(copyPlugin(prog, L"cf-fixture", target, false) == PluginCopyStatus::AlreadyThere);
	CHECK(copyPlugin(prog, L"helper", target, false) == PluginCopyStatus::Failed);
	CHECK(!fs::exists(target / L"helper")); // nothing half-made is left
	CHECK(copyPlugin(prog, L"..\\evil", target, false) == PluginCopyStatus::Failed);
	const fs::path portableTarget = base / L"portable" / L"plugins";
	CHECK(copyPlugin(prog, L"cf-fixture", portableTarget, true) == PluginCopyStatus::Copied);
	CHECK(fs::is_regular_file(portableTarget / L"cf-fixture" / L"cf-fixture.dll"));
	CHECK(fs::is_regular_file(portableTarget / L"cf-fixture" / L"data" / L"locale" / L"en-US.ini"));

	// ---- 5b. the elevated helper (revised ruling): the plugins are staged as this user, then ONE run of the helper
	// copies the staging folder into the plugin folder. The runner stands in for ShellExecuteExW("runas"): here it runs
	// robocopy unelevated (no UAC in a test), or answers as if the person declined.
	{
		const fs::path elevatedTarget = base / L"elevated" / L"plugins";
		fs::create_directories(elevatedTarget / L"existing");
		std::vector<std::wstring> seenExe, seenArgs;
		const ElevatedRunner unelevated = [&](const std::wstring &exe, const std::wstring &args) {
			seenExe.push_back(exe);
			seenArgs.push_back(args);
			return ElevatedRun{true, runRobocopy(args)};
		};
		std::vector<std::wstring> copied;
		CHECK(copyPluginsElevated(prog, {L"cf-fixture"}, elevatedTarget, unelevated, &copied) == ElevatedCopy::Copied);
		CHECK(copied == (std::vector<std::wstring>{L"cf-fixture"}));
		CHECK(seenExe.size() == 1); // one helper for every plugin
		CHECK(seenExe.size() == 1 && seenExe[0].size() > 13 &&
		      _wcsicmp(seenExe[0].c_str() + seenExe[0].size() - 13, L"\\robocopy.exe") == 0);
		CHECK(seenArgs.size() == 1 && seenArgs[0].find(L"\"" + elevatedTarget.wstring() + L"\"") != std::wstring::npos);
		CHECK(seenArgs.size() == 1 && seenArgs[0].find(L"/XC /XN /XO") != std::wstring::npos);
		CHECK(readFile(elevatedTarget / L"cf-fixture" / L"bin" / L"64bit" / L"cf-fixture.dll") == modulePe());
		CHECK(fs::is_regular_file(elevatedTarget / L"cf-fixture" / L"data" / L"locale" / L"en-US.ini"));
		// The staging folder is gone afterwards.
		const fs::path staging = fs::path(seenArgs[0].substr(1, seenArgs[0].find(L'"', 1) - 1));
		CHECK(staging.filename().wstring().rfind(L"cf-plugin-copy-", 0) == 0);
		CHECK(!fs::exists(staging));
		// Declined: nothing copied, nothing left behind, and the caller falls back to the manual steps.
		// The decline is Windows' own answer: the launch call fails with ERROR_CANCELLED (1223). The injected launch
		// also checks what would go to Windows: the runas verb, robocopy and the exact arguments.
		bool launchChecked = false;
		const ElevatedRunner declined = [&](const std::wstring &exe, const std::wstring &args) {
			seenArgs.push_back(args);
			return runElevated(exe, args, [&](SHELLEXECUTEINFOW &sei, DWORD &error) {
				launchChecked = std::wstring(sei.lpVerb) == L"runas" && std::wstring(sei.lpFile) == exe &&
						std::wstring(sei.lpParameters) == args &&
						(sei.fMask & SEE_MASK_NOCLOSEPROCESS) != 0;
				error = ERROR_CANCELLED;
				return false;
			});
		};
		copied.clear();
		CHECK(copyPluginsElevated(prog, {L"cf-fixture"}, base / L"elevated2", declined, &copied) ==
		      ElevatedCopy::Declined);
		CHECK(launchChecked);
		CHECK(copied.empty());
		CHECK(!fs::exists(base / L"elevated2" / L"cf-fixture"));
		// What the page then shows: the list and the manual steps.
		const std::vector<std::string> declinedLines = elevatedCopyLines(
			ElevatedCopy::Declined, copied, {L"cf-fixture"}, prog.wstring(), (base / L"elevated2").wstring());
		CHECK(declinedLines.size() == 2);
		CHECK(declinedLines[0].find("permission was not given") != std::string::npos);
		CHECK(declinedLines[1].find("cf-fixture.dll") != std::string::npos &&
		      declinedLines[1].find("bin\\64bit") != std::string::npos);
		CHECK(afterElevatedCopy(ElevatedCopy::Declined) == PluginCopyMode::Manual);
		// Another launch failure (no prompt could be shown) is Failed, with the same fallback.
		const ElevatedRunner broken = [](const std::wstring &exe, const std::wstring &args) {
			return runElevated(exe, args, [](SHELLEXECUTEINFOW &, DWORD &error) {
				error = ERROR_ACCESS_DENIED;
				return false;
			});
		};
		CHECK(copyPluginsElevated(prog, {L"cf-fixture"}, base / L"elevated5", broken, &copied) == ElevatedCopy::Failed);
		const fs::path staging2 = fs::path(seenArgs.back().substr(1, seenArgs.back().find(L'"', 1) - 1));
		CHECK(!fs::exists(staging2));
		// A helper that ran but did not copy everything: Partial, with only what is really there.
		const ElevatedRunner nothing = [](const std::wstring &, const std::wstring &) { return ElevatedRun{true, 0}; };
		copied.clear();
		CHECK(copyPluginsElevated(prog, {L"cf-fixture"}, base / L"elevated3", nothing, &copied) == ElevatedCopy::Failed);
		CHECK(copied.empty());
		// A plugin that cannot even be staged (not a module) never reaches the helper.
		const std::size_t runs = seenArgs.size();
		CHECK(copyPluginsElevated(prog, {L"helper"}, base / L"elevated4", declined, &copied) == ElevatedCopy::Failed);
		CHECK(seenArgs.size() == runs);
	}

	// ---- 6. the wizard's state file round trip through the folder
	NextStart n;
	n.browserPending = true;
	n.lines = {"line"};
	CHECK(writeNextStart(root, n));
	const auto back = readNextStart(root);
	CHECK(back.has_value() && back->browserPending && back->lines == n.lines);
	CHECK(!readNextStart(root2).has_value());
	writeFile(root / L"plugin_config" / L"certifried-bridge" / L"first-run.json", "{broken");
	CHECK(!readNextStart(root).has_value());

	// ---- 7. fix round 1: the markers the trigger reads (Setup's copy, the wizard done)
	{
		const fs::path r = base / L"markers";
		CHECK(!setupCopiedObs(r) && !firstRunDone(r));
		writeFile(r / L"plugin_config" / L"certifried-bridge" / L"setup-copied-obs", "copied by Setup\r\n");
		CHECK(setupCopiedObs(r));
		CHECK(markFirstRunDone(r));
		CHECK(firstRunDone(r));
		CHECK(fs::is_regular_file(r / L"plugin_config" / L"certifried-bridge" / L"first-run.done"));
	}

	std::error_code ec;
	fs::remove_all(base, ec);
	return CHECK_RESULT();
}
