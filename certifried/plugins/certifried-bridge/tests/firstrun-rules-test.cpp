// Task 4.1: the first-run wizard's pure rules (src/firstrun/firstrun-rules.hpp): which third-party plugins are offered
// for copying, plain MP4 detection from a profile's basic.ini text, the installer's script path rule, the backup names,
// the performance guard's recommendation and the Studio import reply as untrusted input, and the PE export check.

#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "check.hpp"
#include "firstrun/firstrun-rules.hpp"

using namespace cf::firstrun;

namespace {

std::vector<std::wstring> names(const std::vector<PluginChoice> &choices, PluginVerdict verdict)
{
	std::vector<std::wstring> out;
	for (const PluginChoice &c : choices) {
		if (c.verdict == verdict) {
			out.push_back(c.name);
		}
	}
	return out;
}

void testSharedList()
{
	// The installer reads the same header (certifried/shared/obs-import-list.h).
	CHECK(splitList("a|b||c|") == (std::vector<std::string>{"a", "b", "c"}));
	CHECK(splitList("").empty());
	CHECK(obsImportDirs() == (std::vector<std::string>{"basic", "plugin_config", "scripts"}));
	CHECK(obsImportFiles() == (std::vector<std::string>{"global.ini", "user.ini"}));
	const std::vector<std::string> cache = browserCacheDirs();
	CHECK(cache.size() == 19);
	CHECK(cache.front() == "Cache");
	CHECK(cache.back() == "OnDeviceHeadSuggestModel");
	// robocopy's arguments as the installer's RoboCopyTree builds them, each /XD name quoted.
	CHECK(robocopyArgs(L"C:\\a b", L"D:\\c", {L"Code Cache", L"x"}) ==
	      L"\"C:\\a b\" \"D:\\c\" /E /XJ /R:0 /W:0 /NP /NFL /NDL /NJH /XD \"Code Cache\" \"x\"");
	CHECK(robocopyArgs(L"C:\\a", L"D:\\c", {}) == L"\"C:\\a\" \"D:\\c\" /E /XJ /R:0 /W:0 /NP /NFL /NDL /NJH");
}

void testPluginSelection()
{
	// dllStems: only .dll files (any case) are plugins; folders and other files are not.
	const std::vector<ListedEntry> listing = {
		{L"obs-ndi.dll", false},        {L"obs-ndi.pdb", false},      {L"StreamFX.DLL", false},
		{L"folder.dll", true},          {L"readme.txt", false},       {L"obs-ffmpeg.dll", false},
		{L"Processing.NDI.Lib.x64.dll", false}, {L"move-transition.dll", false}, {L"obs-ndi.dll", false},
	};
	const std::vector<std::wstring> stems = dllStems(listing);
	CHECK(stems == (std::vector<std::wstring>{L"move-transition", L"obs-ffmpeg", L"obs-ndi",
						   L"Processing.NDI.Lib.x64", L"StreamFX"}));

	const std::vector<PluginCandidate> stock = {
		{L"obs-ndi", true, true},
		{L"StreamFX", true, false},
		{L"obs-ffmpeg", true, true},              // first-party (the app's own list)
		{L"enc-amf", true, false},                // first-party in older OBS versions
		{L"Processing.NDI.Lib.x64", false, false}, // a helper DLL, not an OBS module
		{L"move-transition", true, true},         // already in the target folder
		{L"bad name?", true, false},
		{L"CON", true, false},
	};
	const std::vector<std::wstring> firstParty = {L"obs-ffmpeg", L"win-capture"};
	// The target folder: plugins already there are folders (or files) named like the plugin, in any case.
	const std::vector<ListedEntry> target = {{L"Move-Transition", true}, {L"other", true}};
	const std::vector<PluginChoice> choices = classifyPlugins(stock, firstParty, target);
	CHECK(choices.size() == stock.size());
	CHECK(names(choices, PluginVerdict::Offer) == (std::vector<std::wstring>{L"obs-ndi", L"StreamFX"}));
	CHECK(names(choices, PluginVerdict::FirstParty) == (std::vector<std::wstring>{L"obs-ffmpeg", L"enc-amf"}));
	CHECK(names(choices, PluginVerdict::NotAModule) == (std::vector<std::wstring>{L"Processing.NDI.Lib.x64"}));
	CHECK(names(choices, PluginVerdict::AlreadyThere) == (std::vector<std::wstring>{L"move-transition"}));
	CHECK(names(choices, PluginVerdict::BadName) == (std::vector<std::wstring>{L"bad name?", L"CON"}));
	CHECK(choices[0].hasData && !choices[1].hasData);

	// A file in the target with the plugin's name also counts as already there (nothing is ever written over it).
	CHECK(names(classifyPlugins({{L"obs-ndi", true, false}}, {}, {{L"OBS-NDI", false}}), PluginVerdict::AlreadyThere)
		      .size() == 1);
	// At most kMaxPlugins are offered; the rest are not.
	std::vector<PluginCandidate> many;
	for (size_t i = 0; i < kMaxPlugins + 5; ++i) {
		many.push_back({L"plugin-" + std::to_wstring(i), true, false});
	}
	CHECK(names(classifyPlugins(many, {}, {}), PluginVerdict::Offer).size() == kMaxPlugins);

	CHECK(safePluginName(L"obs-ndi"));
	CHECK(safePluginName(L"StreamFX_2.0 (beta)"));
	CHECK(!safePluginName(L""));
	CHECK(!safePluginName(L"."));
	CHECK(!safePluginName(L".."));
	CHECK(!safePluginName(L"a\\b"));
	CHECK(!safePluginName(L"a/b"));
	CHECK(!safePluginName(L"a:b"));
	CHECK(!safePluginName(L"trailing."));
	CHECK(!safePluginName(L"trailing "));
	CHECK(!safePluginName(L"nul"));
	CHECK(!safePluginName(L"COM1"));
	CHECK(!safePluginName(L"lpt9.txt"));
	CHECK(!safePluginName(std::wstring(65, L'a')));
	CHECK(!safePluginName(L"tab\there"));

	// Revised ruling: first as this user; a folder this user cannot write gets the offer of ONE elevated copy (the
	// person clicks it; never in CI's accept-all run); declined or failed falls back to the list and manual steps.
	CHECK(pluginCopyMode(0, true, true) == PluginCopyMode::Nothing);
	CHECK(pluginCopyMode(0, false, true) == PluginCopyMode::Nothing);
	CHECK(pluginCopyMode(2, true, true) == PluginCopyMode::Copy);
	CHECK(pluginCopyMode(2, true, false) == PluginCopyMode::Copy);
	CHECK(pluginCopyMode(2, false, true) == PluginCopyMode::Elevate);
	CHECK(pluginCopyMode(2, false, false) == PluginCopyMode::Manual);
	CHECK(afterElevatedCopy(ElevatedCopy::Copied) == PluginCopyMode::Nothing);
	CHECK(afterElevatedCopy(ElevatedCopy::Declined) == PluginCopyMode::Manual);
	CHECK(afterElevatedCopy(ElevatedCopy::Failed) == PluginCopyMode::Manual);
	CHECK(afterElevatedCopy(ElevatedCopy::Partial) == PluginCopyMode::Manual);
	// The elevated helper's exact command line: robocopy from the staging folder (made as this user) into the plugin
	// folder, every path quoted, only files that are not there yet (/XC /XN /XO: nothing is ever overwritten).
	CHECK(elevatedCopyArgs(L"C:\\Users\\A B\\AppData\\Local\\Temp\\cf-plugin-copy-1",
			       L"C:\\ProgramData\\obs-studio\\plugins") ==
	      L"\"C:\\Users\\A B\\AppData\\Local\\Temp\\cf-plugin-copy-1\" \"C:\\ProgramData\\obs-studio\\plugins\" "
	      L"/E /XJ /R:0 /W:0 /NP /NFL /NDL /NJH /XC /XN /XO");
	const std::string steps = manualPluginSteps({L"obs-ndi", L"StreamFX"}, L"C:\\Program Files\\obs-studio",
						    L"C:\\ProgramData\\obs-studio\\plugins", false);
	CHECK(steps.find("C:\\Program Files\\obs-studio\\obs-plugins\\64bit\\obs-ndi.dll") != std::string::npos);
	CHECK(steps.find("C:\\ProgramData\\obs-studio\\plugins\\obs-ndi\\bin\\64bit") != std::string::npos);
	CHECK(steps.find("C:\\Program Files\\obs-studio\\data\\obs-plugins\\StreamFX") != std::string::npos);
	CHECK(steps.find("C:\\ProgramData\\obs-studio\\plugins\\StreamFX\\data") != std::string::npos);
	CHECK(steps.find("administrator") != std::string::npos);
	// Portable: <app>\plugins\<name>\<name>.dll, no bin\64bit (OBS's portable plugin folder).
	const std::string portable =
		manualPluginSteps({L"obs-ndi"}, L"C:\\OBS", L"D:\\CertiFried Portable\\plugins", true);
	CHECK(portable.find("D:\\CertiFried Portable\\plugins\\obs-ndi\\") != std::string::npos);
	CHECK(portable.find("bin\\64bit") == std::string::npos);
	CHECK(pluginBinaryDir(L"C:\\T", L"x", false) == L"C:\\T\\x\\bin\\64bit");
	CHECK(pluginBinaryDir(L"C:\\T", L"x", true) == L"C:\\T\\x");
}

void testPlainMp4()
{
	// Simple mode (the default when [Output] Mode is missing) records with [SimpleOutput] RecFormat2.
	CHECK(plainMp4RecordingKey("[SimpleOutput]\r\nRecFormat2=mp4\r\n") == (IniKey{"SimpleOutput", "RecFormat2"}));
	CHECK(plainMp4RecordingKey("\xEF\xBB\xBF[Output]\nMode=Simple\n[SimpleOutput]\nRecFormat2=mp4\n") ==
	      (IniKey{"SimpleOutput", "RecFormat2"}));
	CHECK(!plainMp4RecordingKey("[SimpleOutput]\nRecFormat2=hybrid_mp4\n"));
	CHECK(!plainMp4RecordingKey("[SimpleOutput]\nRecFormat2=mkv\n"));
	CHECK(!plainMp4RecordingKey("[SimpleOutput]\nRecFormat2=fragmented_mp4\n"));
	// No format at all: OBS 33's default container (hybrid MP4) applies.
	CHECK(!plainMp4RecordingKey("[SimpleOutput]\nVBitrate=6000\n"));
	CHECK(!plainMp4RecordingKey(""));
	// An older profile with only RecFormat: OBS moves it to RecFormat2 on load, so RecFormat2 is the key to set.
	CHECK(plainMp4RecordingKey("[SimpleOutput]\nRecFormat=mp4\n") == (IniKey{"SimpleOutput", "RecFormat2"}));
	CHECK(!plainMp4RecordingKey("[SimpleOutput]\nRecFormat=mp4\nRecFormat2=mkv\n"));
	// Advanced mode: [AdvOut] RecFormat2, only for the standard recording (RecType missing or Standard).
	CHECK(plainMp4RecordingKey("[Output]\nMode=Advanced\n[AdvOut]\nRecFormat2=mp4\n") ==
	      (IniKey{"AdvOut", "RecFormat2"}));
	CHECK(plainMp4RecordingKey("[Output]\nMode=Advanced\n[AdvOut]\nRecType=Standard\nRecFormat2=mp4\n") ==
	      (IniKey{"AdvOut", "RecFormat2"}));
	CHECK(!plainMp4RecordingKey("[Output]\nMode=Advanced\n[AdvOut]\nRecType=FFmpeg\nRecFormat2=mp4\n"));
	// The other mode's key does not count.
	CHECK(!plainMp4RecordingKey("[Output]\nMode=Advanced\n[SimpleOutput]\nRecFormat2=mp4\n"));
	CHECK(!plainMp4RecordingKey("[Output]\nMode=Simple\n[AdvOut]\nRecFormat2=mp4\n"));
	// Sections and keys are matched exactly; values are trimmed; comments and junk lines are ignored.
	CHECK(plainMp4RecordingKey("; note\n[SimpleOutput]\n  RecFormat2 = mp4  \njunk\n") ==
	      (IniKey{"SimpleOutput", "RecFormat2"}));
	CHECK(!plainMp4RecordingKey("[simpleoutput]\nRecFormat2=mp4\n"));
	CHECK(iniValue("[A]\nk=1\n[B]\nk=2\n", "B", "k") == std::optional<std::string>("2"));
	CHECK(!iniValue("[A]\nk=1\n", "B", "k"));
	CHECK(advancedOutputMode("[Output]\nMode=Advanced\n"));
	CHECK(!advancedOutputMode("[Output]\nMode=Simple\n"));
	CHECK(!advancedOutputMode(""));
}

void testIniSet()
{
	// A key in its section is replaced in place; the line ending and every other line are kept.
	CHECK(iniSet("[Video]\r\nBaseCX=1920\r\nBaseCY=1080\r\n", "Video", "BaseCX", "1280") ==
	      "[Video]\r\nBaseCX=1280\r\nBaseCY=1080\r\n");
	CHECK(iniSet("[Video]\n  BaseCX = 1920\n", "Video", "BaseCX", "1280") == "[Video]\nBaseCX=1280\n");
	// Missing key: added at the end of its section, before the next section and its blank lines.
	CHECK(iniSet("[Video]\nBaseCX=1\n\n[Audio]\nx=1\n", "Video", "FPSType", "0") ==
	      "[Video]\nBaseCX=1\nFPSType=0\n\n[Audio]\nx=1\n");
	// Missing section: appended.
	CHECK(iniSet("[Audio]\nx=1\n", "Video", "FPSType", "0") == "[Audio]\nx=1\n\n[Video]\nFPSType=0\n");
	CHECK(iniSet("[Audio]\nx=1", "Video", "FPSType", "0") == "[Audio]\nx=1\n\n[Video]\nFPSType=0\n");
	CHECK(iniSet("", "Video", "FPSType", "0") == "[Video]\nFPSType=0\n");
	// The BOM stays; the same key in another section is not touched; only the first occurrence changes.
	CHECK(iniSet("\xEF\xBB\xBF[A]\nk=1\n[B]\nk=2\nk=3\n", "B", "k", "9") == "\xEF\xBB\xBF[A]\nk=1\n[B]\nk=9\nk=3\n");
	// What iniSet writes, iniValue reads back.
	const std::string t = iniSet(iniSet("[Output]\nMode=Simple\n", "SimpleOutput", "RecFormat2", kHybridMp4),
				     "SimpleOutput", "VBitrate", "3000");
	CHECK(iniValue(t, "SimpleOutput", "RecFormat2") == std::optional<std::string>("hybrid_mp4"));
	CHECK(iniValue(t, "SimpleOutput", "VBitrate") == std::optional<std::string>("3000"));
	CHECK(!plainMp4RecordingKey(iniSet("[SimpleOutput]\nRecFormat2=mp4\n", "SimpleOutput", "RecFormat2", kHybridMp4)));
}

void testScripts()
{
	const std::string oldPrefix = "\"C:/Users/x/AppData/Roaming/obs-studio/scripts/";
	const std::string newPrefix = "\"C:/Users/x/AppData/Roaming/certifried-studio-app/scripts/";
	const std::string text = "{\n  \"modules\": {\n    \"scripts-tool\": [\n"
				 "      { \"path\": \"C:/Users/x/AppData/Roaming/obs-studio/scripts/a.lua\" },\r\n"
				 "      { \"path\": \"C:/Program Files/obs-studio/data/x.py\" }\n"
				 "    ]\n  },\n  \"name\": \"\xE2\x9C\x93\"\n}";
	const ScriptPoint p = pointScriptsAtCopy(text, oldPrefix, newPrefix);
	CHECK(p.changed == 1);
	CHECK(p.leftAlone == 1);
	CHECK(p.text.find(newPrefix + "a.lua\" },\r\n") != std::string::npos);
	CHECK(p.text.find(oldPrefix) == std::string::npos);
	CHECK(p.text.find("C:/Program Files/obs-studio/data/x.py") != std::string::npos);
	CHECK(p.text.find("\xE2\x9C\x93") != std::string::npos);
	CHECK(p.text.size() == text.size() + newPrefix.size() - oldPrefix.size());
	// Case matters (the installer's StringChangeEx), and a path not right after a quote is not changed.
	const ScriptPoint q = pointScriptsAtCopy("\"path\": \"c:/users/x/appdata/roaming/obs-studio/scripts/a.lua\"\n"
						 "x C:/Users/x/AppData/Roaming/obs-studio/scripts/b.lua\n",
						 oldPrefix, newPrefix);
	CHECK(q.changed == 0);
	CHECK(q.leftAlone == 1);
	CHECK(isScriptPathLine("  \"PATH\": \"x.LUA\","));
	CHECK(!isScriptPathLine("\"path\": \"x.txt\""));
	CHECK(scriptsPrefix(L"C:\\Users\\x\\AppData\\Roaming\\obs-studio") == oldPrefix);
	CHECK(toForwardSlashes(L"C:\\a\\b") == "C:/a/b");
}

void testBackups()
{
	std::tm t{};
	t.tm_year = 126;
	t.tm_mon = 11;
	t.tm_mday = 3;
	t.tm_hour = 4;
	t.tm_min = 5;
	t.tm_sec = 6;
	CHECK(backupStamp(t) == "2026-12-03_040506");
	CHECK(backupName("2026-12-03_040506", {}) == "2026-12-03_040506-before-first-run");
	CHECK(backupName("2026-12-03_040506", {"2026-12-03_040506-before-first-run"}) ==
	      "2026-12-03_040506-before-first-run-2");
	CHECK(backupName("2026-12-03_040506",
			 {"2026-12-03_040506-before-first-run", "2026-12-03_040506-before-first-run-2"}) ==
	      "2026-12-03_040506-before-first-run-3");
	// The installer's IsBackupName: every kind of backup counts in one keep-5 set (ruling R13).
	CHECK(isBackupName("2026-12-03_040506-before-first-run"));
	CHECK(isBackupName("2026-12-03_040506-before-studio-import"));
	CHECK(isBackupName("2026-12-03_040506-before-33.0.3-cf.100-2"));
	CHECK(!isBackupName("2026-12-03_040506-before-"));
	CHECK(!isBackupName("2026-12-0x_040506-before-first-run"));
	CHECK(!isBackupName("notes"));
	CHECK(!isBackupName("2026-12-03_040506-before-a\\b"));
	CHECK(!isBackupName("2026-12-03_040506-before-a/b"));
	// Final review I5: only the installer's version backups and this wizard's first-run backups are pruned; a milestone
	// backup (-before-studio-import, -before-veyra-source, any other name) is never pruned and does not count.
	CHECK(isPrunableBackupName("2026-12-03_040506-before-first-run"));
	CHECK(isPrunableBackupName("2026-12-03_040506-before-first-run-2"));
	CHECK(isPrunableBackupName("2026-12-03_040506-before-33.0.3-cf.100"));
	CHECK(isPrunableBackupName("2026-12-03_040506-before-33.0.3-cf.100-2"));
	CHECK(isPrunableBackupName("2026-12-03_040506-before-34.1.0-cf.7"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-studio-import"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-studio-import-2"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-veyra-source"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-x"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-first-run-"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-first-run-x"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-first-runner"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-33.0.3"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-33.0.3-cf."));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-33.0.3-cf.1-"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-33.0.3-cf.1-beta"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-33.0.3-cf.1-veyra-source"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-v33.0.3-cf.1"));
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-33.0.3-cf.1234567890")); // the installer reads 1-9 digits
	CHECK(!isPrunableBackupName("2026-12-03_040506-before-first-run-1234567890"));
	CHECK(!isPrunableBackupName("notes"));
	CHECK(!isPrunableBackupName("2026-12-0x_040506-before-first-run"));
	const std::vector<std::string> all = {
		"2026-12-01_000000-before-first-run", "notes", "2026-12-06_000000-before-x",
		"2026-12-02_000000-before-studio-import", "2026-12-03_000000-before-33.0.3-cf.1",
		"2026-12-04_000000-before-first-run", "2026-12-05_000000-before-first-run",
		"2026-11-30_000000-before-veyra-source",
	};
	// Four prunable backups: keep 5 deletes nothing; keep 3 deletes the oldest prunable one only.
	CHECK(backupsToPrune(all, 5).empty());
	CHECK(backupsToPrune(all, 4).empty());
	CHECK(backupsToPrune(all, 3) == (std::vector<std::string>{"2026-12-01_000000-before-first-run"}));
	CHECK(backupsToPrune(all, 1) == (std::vector<std::string>{"2026-12-01_000000-before-first-run",
								     "2026-12-03_000000-before-33.0.3-cf.1",
								     "2026-12-04_000000-before-first-run"}));
	CHECK(backupsToPrune(all, 0).size() == 4);
}

// Final review m4: the menu item is off while an output runs, and says why.
void testWizardMenuItem()
{
	const WizardMenuItem idle = wizardMenuItem(false);
	CHECK(idle.enabled && idle.text == "Run the first-run wizard again\xE2\x80\xA6");
	const WizardMenuItem live = wizardMenuItem(true);
	CHECK(!live.enabled && live.text.find("not while live or recording") != std::string::npos);
}

void testRecommendation()
{
	const std::string good =
		R"({"tier":3,"encoder":"nvenc_h264","canvas":[1920,1080],"output":[1920,1080],"fps":60,)"
		R"("downscaleFilter":"lanczos","bitrateKbps":6000,"reasons":["One.","Two."]})";
	const auto r = parseRecommendation(good);
	CHECK(r.has_value());
	if (r) {
		CHECK(r->tier == 3 && r->encoder == "nvenc_h264" && r->canvasW == 1920 && r->canvasH == 1080);
		CHECK(r->outputW == 1920 && r->outputH == 1080 && r->fps == 60 && r->filter == "lanczos");
		CHECK(r->bitrateKbps == 6000 && r->reasons.size() == 2);
		// A fresh profile: the tier's canvas and output.
		const TierVideo fresh = tierVideo(*r, false, std::nullopt, false);
		const auto simple = tierChanges(*r, fresh, false, "");
		CHECK(simple.size() == 9);
		CHECK(simple[0].section == "Video" && simple[0].key == "BaseCX" && simple[0].value == "1920");
		bool sawEncoder = false, sawBitrate = false, sawFps = false, sawScale = false;
		for (const ConfigChange &c : simple) {
			sawEncoder |= c.section == "SimpleOutput" && c.key == "StreamEncoder" && c.value == "nvenc";
			sawBitrate |= c.section == "SimpleOutput" && c.key == "VBitrate" && c.value == "6000";
			sawFps |= c.section == "Video" && c.key == "FPSCommon" && c.value == "60";
			sawScale |= c.section == "Video" && c.key == "ScaleType" && c.value == "lanczos";
		}
		CHECK(sawEncoder && sawBitrate && sawFps && sawScale);
		const auto adv = tierChanges(*r, fresh, true, "obs_nvenc_h264_tex");
		bool advEncoder = false, noSimple = true;
		for (const ConfigChange &c : adv) {
			advEncoder |= c.section == "AdvOut" && c.key == "Encoder" && c.value == "obs_nvenc_h264_tex";
			noSimple &= c.section != "SimpleOutput";
		}
		CHECK(advEncoder && noSimple);
		// Advanced without a registered id of that encoder: the video settings only.
		for (const ConfigChange &c : tierChanges(*r, fresh, true, "")) {
			CHECK(c.section == "Video");
		}
	}
	CHECK(simpleEncoderName("x264") == std::string("x264"));
	CHECK(simpleEncoderName("amf_h264") == std::string("amd"));
	CHECK(simpleEncoderName("qsv_h264") == std::string("qsv"));
	CHECK(simpleEncoderName("nvenc_av1") == nullptr);
	CHECK(advancedEncoderIds("nvenc_h264") ==
	      (std::vector<std::string>{"obs_nvenc_h264_tex", "jim_nvenc", "ffmpeg_nvenc"}));
	CHECK(advancedEncoderIds("x264") == (std::vector<std::string>{"obs_x264"}));
	CHECK(advancedEncoderIds("bogus").empty());

	// Untrusted: wrong types, out of range values and oversize input are refused.
	CHECK(!parseRecommendation("not json"));
	CHECK(!parseRecommendation("{\"recommendation\":null}"));
	CHECK(!parseRecommendation(R"({"tier":"3","encoder":"x264","canvas":[1280,720],"output":[1280,720],"fps":30,"downscaleFilter":"bicubic","bitrateKbps":3000,"reasons":[]})"));
	CHECK(!parseRecommendation(R"({"tier":5,"encoder":"x264","canvas":[1280,720],"output":[1280,720],"fps":30,"downscaleFilter":"bicubic","bitrateKbps":3000,"reasons":[]})"));
	CHECK(!parseRecommendation(R"({"tier":1,"encoder":"evil","canvas":[1280,720],"output":[1280,720],"fps":30,"downscaleFilter":"bicubic","bitrateKbps":3000,"reasons":[]})"));
	CHECK(!parseRecommendation(R"({"tier":1,"encoder":"x264","canvas":[1280,99999],"output":[1280,720],"fps":30,"downscaleFilter":"bicubic","bitrateKbps":3000,"reasons":[]})"));
	CHECK(!parseRecommendation(R"({"tier":1,"encoder":"x264","canvas":[1280,720],"output":[1280,720],"fps":31,"downscaleFilter":"bicubic","bitrateKbps":3000,"reasons":[]})"));
	CHECK(!parseRecommendation(R"({"tier":1,"encoder":"x264","canvas":[1280,720],"output":[1280,720],"fps":30,"downscaleFilter":"point","bitrateKbps":3000,"reasons":[]})"));
	CHECK(!parseRecommendation(R"({"tier":1,"encoder":"x264","canvas":[1280,720],"output":[1280,720],"fps":30,"downscaleFilter":"bicubic","bitrateKbps":0,"reasons":[]})"));
	CHECK(!parseRecommendation(std::string(70000, ' ') + good));
	// Reasons: strings only, at most 16, each cut to 400 bytes.
	const auto cut = parseRecommendation(
		R"({"tier":1,"encoder":"x264","canvas":[1280,720],"output":[1280,720],"fps":30,"downscaleFilter":"bicubic","bitrateKbps":3000,"reasons":[")" +
		std::string(1000, 'a') + R"(",5,"ok"]})");
	CHECK(cut.has_value() && cut->reasons.size() == 2 && cut->reasons[0].size() == 400);

	// Advanced mode's stream bitrate lives in the profile's streamEncoder.json.
	CHECK(withStreamBitrate("{\"rate_control\":\"CBR\",\"bitrate\":2500}", 6000) ==
	      std::optional<std::string>("{\"bitrate\":6000,\"rate_control\":\"CBR\"}"));
	CHECK(withStreamBitrate("", 3000) == std::optional<std::string>("{\"bitrate\":3000}"));
	CHECK(!withStreamBitrate("[1,2]", 3000));
	CHECK(!withStreamBitrate("{broken", 3000));
}

// Controller ruling (Task 4.4a): Apply on an imported profile keeps its canvas and sets only the output (never larger
// than the canvas), the frame rate, the encoder and the bitrate; "Also shrink the canvas" is a separate choice.
void testTierVideo()
{
	const auto r = parseRecommendation(
		R"({"tier":4,"encoder":"nvenc_h264","canvas":[1920,1080],"output":[1920,1080],"fps":60,"downscaleFilter":"lanczos","bitrateKbps":8000,"reasons":[]})");
	CHECK(r.has_value());
	if (!r) {
		return;
	}
	auto value = [](const std::vector<ConfigChange> &cs, const char *key) -> std::optional<std::string> {
		for (const ConfigChange &c : cs) {
			if (c.section == "Video" && c.key == key) {
				return c.value;
			}
		}
		return std::nullopt;
	};

	// The canvas of a profile's basic.ini: both numbers, in range, else none.
	CHECK(profileCanvas("[Video]\r\nBaseCX=2560\r\nBaseCY=1440\r\n") == std::optional<VideoSize>(VideoSize{2560, 1440}));
	CHECK(!profileCanvas("[Video]\nBaseCX=2560\n"));
	CHECK(!profileCanvas("[Video]\nBaseCX=2560\nBaseCY=-1\n"));
	CHECK(!profileCanvas("[Video]\nBaseCX=99999\nBaseCY=1440\n"));
	CHECK(!profileCanvas("[Video]\nBaseCX=1\nBaseCY=1440\n"));
	CHECK(!profileCanvas("[Video]\nBaseCX=2560x\nBaseCY=1440\n"));
	CHECK(!profileCanvas("[Output]\nBaseCX=2560\nBaseCY=1440\n"));
	CHECK(!profileCanvas(""));

	// Fitting the output into a canvas: aspect kept, never larger, even sizes.
	CHECK(fitInto({2560, 1440}, {1920, 1080}) == (VideoSize{1920, 1080}));
	CHECK(fitInto({3440, 1440}, {1920, 1080}) == (VideoSize{1920, 802})); // ultrawide: width decides (803.7 -> 802)
	CHECK(fitInto({1080, 1920}, {1920, 1080}) == (VideoSize{606, 1080})); // portrait: height decides (607.5 -> 606)
	CHECK(fitInto({1280, 720}, {1920, 1080}) == (VideoSize{1280, 720}));  // fits already: its own size
	CHECK(fitInto({1365, 767}, {1920, 1080}) == (VideoSize{1364, 766}));  // odd sizes made even
	CHECK(fitInto({1920, 1080}, {1920, 1080}) == (VideoSize{1920, 1080}));

	// 1. Imported, larger than the tier's canvas (the owner's 2560x1440): the canvas stays, the output is the tier's.
	{
		const std::optional<VideoSize> canvas = VideoSize{2560, 1440};
		CHECK(offerShrinkCanvas(*r, true, canvas));
		const TierVideo v = tierVideo(*r, true, canvas, false);
		CHECK(!v.setCanvas && v.setOutput && v.output == (VideoSize{1920, 1080}));
		const auto cs = tierChanges(*r, v, false, "");
		CHECK(!value(cs, "BaseCX") && !value(cs, "BaseCY"));
		CHECK(value(cs, "OutputCX") == std::optional<std::string>("1920"));
		CHECK(value(cs, "OutputCY") == std::optional<std::string>("1080"));
		CHECK(value(cs, "FPSCommon") == std::optional<std::string>("60"));
		CHECK(value(cs, "ScaleType") == std::optional<std::string>("lanczos"));
		bool encoder = false, bitrate = false;
		for (const ConfigChange &c : cs) {
			encoder |= c.section == "SimpleOutput" && c.key == "StreamEncoder" && c.value == "nvenc";
			bitrate |= c.section == "SimpleOutput" && c.key == "VBitrate" && c.value == "8000";
		}
		CHECK(encoder && bitrate);
		// 4. The checkbox ticked: the tier's canvas and output.
		const TierVideo s = tierVideo(*r, true, canvas, true);
		CHECK(s.setCanvas && s.canvas == (VideoSize{1920, 1080}) && s.setOutput && s.output == (VideoSize{1920, 1080}));
		const auto ss = tierChanges(*r, s, false, "");
		CHECK(value(ss, "BaseCX") == std::optional<std::string>("1920"));
		CHECK(value(ss, "BaseCY") == std::optional<std::string>("1080"));
	}
	// An ultrawide imported canvas: kept; the output keeps its shape inside the tier's output.
	{
		const TierVideo v = tierVideo(*r, true, VideoSize{3440, 1440}, false);
		CHECK(!v.setCanvas && v.setOutput && v.output == (VideoSize{1920, 802}));
	}
	// 2. Imported, smaller than the tier's canvas: kept, no checkbox, and the output is never larger than the canvas.
	{
		const std::optional<VideoSize> canvas = VideoSize{1280, 720};
		CHECK(!offerShrinkCanvas(*r, true, canvas));
		const TierVideo v = tierVideo(*r, true, canvas, false);
		CHECK(!v.setCanvas && v.setOutput && v.output == (VideoSize{1280, 720}));
		// A stray "shrink" (not offered) changes nothing: the canvas would grow.
		const TierVideo t = tierVideo(*r, true, canvas, true);
		CHECK(!t.setCanvas && t.output == (VideoSize{1280, 720}));
		// Only taller than the tier's (a portrait canvas): offered.
		CHECK(offerShrinkCanvas(*r, true, VideoSize{1080, 1920}));
	}
	// 3. A fresh profile (nothing imported): the tier's canvas and output, as before; no checkbox.
	{
		CHECK(!offerShrinkCanvas(*r, false, VideoSize{2560, 1440}));
		for (const std::optional<VideoSize> &canvas : {std::optional<VideoSize>(), std::optional<VideoSize>(VideoSize{2560, 1440})}) {
			const TierVideo v = tierVideo(*r, false, canvas, false);
			CHECK(v.setCanvas && v.canvas == (VideoSize{1920, 1080}) && v.setOutput && v.output == (VideoSize{1920, 1080}));
		}
	}
	// Fix round 1 (controller ruling): only a profile made by this first run is fresh. OBS's own first run with nothing
	// copied: fresh. A copy from OBS Studio, Setup's copy, the wizard after Setup's copy, and the wizard run again from
	// the Tools menu on a profile the person already uses: the canvas stays; only the checkbox shrinks it.
	CHECK(!profileKeepsCanvas(WizardMode::Full, false, false, false));
	CHECK(profileKeepsCanvas(WizardMode::Full, false, true, false));
	CHECK(profileKeepsCanvas(WizardMode::Full, false, false, true));
	CHECK(profileKeepsCanvas(WizardMode::AfterSetupCopy, false, false, true));
	CHECK(profileKeepsCanvas(WizardMode::AfterSetupCopy, false, false, false));
	CHECK(profileKeepsCanvas(WizardMode::Full, true, false, false)); // "Run the first-run wizard again"
	CHECK(profileKeepsCanvas(WizardMode::Full, true, true, true));
	{
		// The re-run on the app's own 2560x1440 profile: kept, output fitted; the checkbox is offered and shrinks it.
		const bool keep = profileKeepsCanvas(WizardMode::Full, true, false, false);
		const TierVideo v = tierVideo(*r, keep, VideoSize{2560, 1440}, false);
		CHECK(!v.setCanvas && v.setOutput && v.output == (VideoSize{1920, 1080}));
		CHECK(offerShrinkCanvas(*r, keep, VideoSize{2560, 1440}));
		const TierVideo s = tierVideo(*r, keep, VideoSize{2560, 1440}, true);
		CHECK(s.setCanvas && s.canvas == (VideoSize{1920, 1080}));
		// The same profile on OBS's own first run with nothing copied (made by this run): the tier's canvas.
		const TierVideo f = tierVideo(*r, profileKeepsCanvas(WizardMode::Full, false, false, false), VideoSize{2560, 1440}, false);
		CHECK(f.setCanvas && f.canvas == (VideoSize{1920, 1080}));
	}
	// An imported profile without a canvas of its own: neither is written (OBS sets them when it loads it).
	{
		CHECK(!offerShrinkCanvas(*r, true, std::nullopt));
		const TierVideo v = tierVideo(*r, true, std::nullopt, true);
		CHECK(!v.setCanvas && !v.setOutput);
		const auto cs = tierChanges(*r, v, false, "");
		CHECK(!value(cs, "BaseCX") && !value(cs, "OutputCX") && !value(cs, "ScaleType"));
		CHECK(value(cs, "FPSCommon") == std::optional<std::string>("60"));
	}
}

void testStudioImport()
{
	const auto s = parseStudioImport(nlohmann::json::parse(
		R"({"ran":true,"state":"done","imported":["settings.json","secrets","Sounds"],"skipped":[],"failed":[],"notices":["Re-enter the OBS password once in Studio"]})"));
	CHECK(s.has_value());
	if (s) {
		const std::vector<std::string> lines = studioImportLines(*s);
		CHECK(!lines.empty());
		CHECK(lines[0].find("settings.json, secrets, Sounds") != std::string::npos);
		CHECK(lines.back() == "Re-enter the OBS password once in Studio");
	}
	// Studio's own summary line (engine-main.js importElectronReply) when it sends one.
	const auto withSummary = parseStudioImport(nlohmann::json::parse(
		R"({"ran":true,"state":"done","imported":["settings.json"],"summary":"Studio brought over your settings from the CertiFried Studio you used before","notices":[]})"));
	CHECK(withSummary.has_value() &&
	      studioImportLines(*withSummary)[0] ==
		      "Studio brought over your settings from the CertiFried Studio you used before.");
	CHECK(!parseStudioImport(nlohmann::json::parse(R"({"state":"done","summary":3})")));
	const auto none = parseStudioImport(nlohmann::json::parse(R"({"ran":false,"state":"none","reason":"no-electron"})"));
	CHECK(none.has_value() && studioImportLines(*none)[0].find("No earlier CertiFried Studio") != std::string::npos);
	const auto existing =
		parseStudioImport(nlohmann::json::parse(R"({"ran":false,"state":"none","reason":"existing-settings"})"));
	CHECK(existing.has_value() && studioImportLines(*existing)[0].find("already has") != std::string::npos);
	CHECK(!parseStudioImport(nlohmann::json::parse("[]")));
	CHECK(!parseStudioImport(nlohmann::json::parse(R"({"state":5})")));
	// Lists: strings only, at most 64 items of at most 300 bytes.
	nlohmann::json big = {{"state", "done"}, {"imported", nlohmann::json::array()}};
	for (int i = 0; i < 100; ++i) {
		big["imported"].push_back(std::string(500, 'x'));
	}
	big["imported"].push_back(7);
	const auto capped = parseStudioImport(big);
	CHECK(capped.has_value() && capped->imported.size() == 64 && capped->imported[0].size() == 300);
}

void testNextStart()
{
	NextStart n;
	n.browserPending = true;
	n.lines = {"Your OBS Studio setup was brought over.", "a \"quoted\" line"};
	const auto back = parseNextStart(nextStartJson(n));
	CHECK(back.has_value() && back->browserPending && back->lines == n.lines && !back->pending);
	// A plan waiting for the app to close: the choices, and the recommendation exactly as the guard gave it.
	PendingPlan plan;
	plan.copySettings = true;
	plan.applyTier = true;
	plan.hybridMp4 = true;
	plan.recommendation = parseRecommendation(
		R"({"tier":1,"encoder":"x264","canvas":[1280,720],"output":[1280,720],"fps":30,"downscaleFilter":"bicubic","bitrateKbps":3000,"reasons":["r"]})");
	CHECK(plan.recommendation.has_value());
	n.pending = plan;
	const auto withPlan = parseNextStart(nextStartJson(n));
	CHECK(withPlan.has_value() && withPlan->pending.has_value());
	if (withPlan && withPlan->pending) {
		const PendingPlan &p = *withPlan->pending;
		CHECK(p.copySettings && p.applyTier && p.hybridMp4);
		CHECK(p.keepCanvas && !p.shrinkCanvas); // the defaults
		CHECK(p.recommendation && p.recommendation->encoder == "x264" && p.recommendation->bitrateKbps == 3000);
	}
	// Task 4.4a: the canvas choices round-trip; missing ones read as imported, not ticked; wrong types are refused.
	plan.keepCanvas = false;
	plan.shrinkCanvas = true;
	n.pending = plan;
	const auto canvasPlan = parseNextStart(nextStartJson(n));
	CHECK(canvasPlan && canvasPlan->pending && !canvasPlan->pending->keepCanvas && canvasPlan->pending->shrinkCanvas);
	const auto oldPlan = parseNextStart(R"({"v":1,"browserPending":false,"lines":[],"pending":{"copySettings":true,"applyTier":false,"hybridMp4":false}})");
	CHECK(oldPlan && oldPlan->pending && oldPlan->pending->keepCanvas && !oldPlan->pending->shrinkCanvas);
	CHECK(!parseNextStart(R"({"v":1,"browserPending":false,"lines":[],"pending":{"copySettings":true,"applyTier":false,"hybridMp4":false,"shrinkCanvas":"yes"}})"));
	CHECK(!parseNextStart(R"({"v":1,"browserPending":false,"lines":[],"pending":{"copySettings":true,"applyTier":false,"hybridMp4":false,"keepCanvas":1}})"));
	// Apply without a valid recommendation is refused as a whole; a bad plan never half-applies.
	CHECK(!parseNextStart(R"({"v":1,"browserPending":false,"lines":[],"pending":{"copySettings":true,"applyTier":true,"hybridMp4":false,"recommendation":{"tier":9}}})"));
	CHECK(!parseNextStart(R"({"v":1,"browserPending":false,"lines":[],"pending":{"copySettings":"yes","applyTier":false,"hybridMp4":false}})"));
	const auto noTier = parseNextStart(R"({"v":1,"browserPending":false,"lines":[],"pending":{"copySettings":true,"applyTier":false,"hybridMp4":false,"recommendation":null}})");
	CHECK(noTier.has_value() && noTier->pending && !noTier->pending->applyTier);
	CHECK(!parseNextStart("{"));
	CHECK(!parseNextStart(R"({"v":2,"browserPending":true,"lines":[]})"));
	CHECK(!parseNextStart(R"({"v":1,"browserPending":"yes","lines":[]})"));
	const auto partial = parseNextStart(R"({"v":1,"browserPending":false,"lines":["a",3,"b"]})");
	CHECK(partial.has_value() && partial->lines == (std::vector<std::string>{"a", "b"}));

	// The profile the copied user.ini names (OBS 31+ user.ini, else the older global.ini).
	CHECK(currentProfileDir("[Basic]\nProfileDir=Main Stream\n", "") == std::optional<std::string>("Main Stream"));
	CHECK(currentProfileDir("[General]\nFirstRun=true\n", "[Basic]\nProfileDir=Old\n") ==
	      std::optional<std::string>("Old"));
	CHECK(!currentProfileDir("[Basic]\nProfileDir=..\\x\n", ""));
	CHECK(!currentProfileDir("[Basic]\nProfileDir=a/b\n", ""));
	CHECK(!currentProfileDir("", ""));
	CHECK(safeFolderName(L"Untitled"));
	CHECK(safeFolderName(L"Stream \u00e9 2"));
	CHECK(!safeFolderName(L"aux.ini"));
	CHECK(!safeFolderName(L"x:y"));
}

// A minimal PE32+ image with one section and an export directory naming `exported`.
std::vector<unsigned char> makePe(const char *exported, bool pe32plus = true)
{
	std::vector<unsigned char> b(0x600, 0);
	auto u16 = [&](size_t at, uint16_t v) { std::memcpy(&b[at], &v, 2); };
	auto u32 = [&](size_t at, uint32_t v) { std::memcpy(&b[at], &v, 4); };
	b[0] = 'M';
	b[1] = 'Z';
	u32(0x3C, 0x80);
	b[0x80] = 'P';
	b[0x81] = 'E';
	const size_t coff = 0x84;
	u16(coff + 0, 0x8664);
	u16(coff + 2, 1);                            // sections
	const uint16_t optSize = pe32plus ? 240 : 224;
	u16(coff + 16, optSize);
	const size_t opt = coff + 20;
	u16(opt, pe32plus ? 0x20B : 0x10B);
	const size_t dirs = opt + (pe32plus ? 112 : 96);
	u32(opt + (pe32plus ? 108 : 92), 16);        // NumberOfRvaAndSizes
	u32(dirs + 0, 0x1000);                       // export directory RVA
	u32(dirs + 4, 0x100);
	const size_t sec = opt + optSize;
	std::memcpy(&b[sec], ".edata", 6);
	u32(sec + 8, 0x200);                         // VirtualSize
	u32(sec + 12, 0x1000);                       // VirtualAddress
	u32(sec + 16, 0x200);                        // SizeOfRawData
	u32(sec + 20, 0x400);                        // PointerToRawData
	const size_t ed = 0x400;                     // export directory at RVA 0x1000
	u32(ed + 24, 2);                             // NumberOfNames
	u32(ed + 32, 0x1040);                        // AddressOfNames
	u32(0x440, 0x1060);
	u32(0x444, 0x1080);
	std::strcpy(reinterpret_cast<char *>(&b[0x460]), "obs_module_name");
	std::strcpy(reinterpret_cast<char *>(&b[0x480]), exported);
	return b;
}

bool exportsIn(const std::vector<unsigned char> &image, const char *symbol)
{
	const ReadAt read = [&image](uint64_t offset, void *out, size_t size) {
		if (offset > image.size() || size > image.size() - offset) {
			return false;
		}
		std::memcpy(out, image.data() + offset, size);
		return true;
	};
	return peExportsSymbol(read, image.size(), symbol);
}

// Fix round 1: when the wizard opens, and what a plan left by a session that never closed becomes.
void testTrigger()
{
	// OBS's own first run (rule F01 calls cf_first_run): the whole wizard, unless it already ran for this config root.
	CHECK(firstRunWizardMode(true, false, false) == WizardMode::Full);
	CHECK(firstRunWizardMode(true, true, false) == WizardMode::Full);
	// Setup copied OBS Studio's settings (so it is not OBS's first run): once, without the OBS copy.
	CHECK(firstRunWizardMode(false, true, false) == WizardMode::AfterSetupCopy);
	// Neither (an install from before the wizard, a later start): nothing.
	CHECK(firstRunWizardMode(false, false, false) == WizardMode::None);
	// Already done (finished or closed once): never again by itself (the Tools menu still opens it).
	CHECK(firstRunWizardMode(true, false, true) == WizardMode::None);
	CHECK(firstRunWizardMode(false, true, true) == WizardMode::None);
	CHECK(firstRunWizardMode(true, true, true) == WizardMode::None);

	// A plan found at the start was never applied (the session that made it did not reach its close): it is dropped,
	// never carried to a later close, and the summary says so and how to run the wizard again.
	NextStart left;
	left.pending = PendingPlan{true, true, false, parseRecommendation(
		R"({"tier":1,"encoder":"x264","canvas":[1280,720],"output":[1280,720],"fps":30,"downscaleFilter":"bicubic","bitrateKbps":3000,"reasons":[]})")};
	left.lines = {"Copied 1 plugin(s) to X."};
	const NextStart dropped = dropUnfinishedPlan(left);
	CHECK(!dropped.pending.has_value());
	CHECK(!dropped.browserPending);
	CHECK(dropped.lines.size() == 2 && dropped.lines[0] == "Copied 1 plugin(s) to X.");
	CHECK(dropped.lines[1].find("did not close normally") != std::string::npos);
	CHECK(dropped.lines[1].find("Run the first-run wizard again") != std::string::npos);
	// Nothing pending: unchanged.
	NextStart fine;
	fine.lines = {"a"};
	CHECK(dropUnfinishedPlan(fine).lines == fine.lines);
}

// Fix round 2: when Finish restarts the app (the same in every mode): anything that needs the app to load it again.
void testRestartDecision()
{
	PendingPlan nothing;
	CHECK(!restartAfterFinish(nothing, 0));
	PendingPlan copy;
	copy.copySettings = true;
	CHECK(restartAfterFinish(copy, 0));
	PendingPlan tier;
	tier.applyTier = true;
	CHECK(restartAfterFinish(tier, 0));
	PendingPlan mp4;
	mp4.hybridMp4 = true;
	CHECK(restartAfterFinish(mp4, 0));
	CHECK(restartAfterFinish(nothing, 1)); // plugins only: they load at the next start
	CHECK(restartAfterFinish(nothing, 3));
	// A plan is saved only for what is applied at the close; plugins alone need no plan.
	CHECK(planNeedsClose(copy) && planNeedsClose(tier) && planNeedsClose(mp4) && !planNeedsClose(nothing));
}

void testPeExports()
{
	CHECK(exportsIn(makePe("obs_module_load"), "obs_module_load"));
	CHECK(exportsIn(makePe("obs_module_load", false), "obs_module_load"));
	CHECK(!exportsIn(makePe("something_else"), "obs_module_load"));
	CHECK(exportsIn(makePe("something_else"), "obs_module_name"));
	// Malformed images are "no", never a crash or a read outside the file.
	std::vector<unsigned char> bad = makePe("obs_module_load");
	bad[0] = 'X';
	CHECK(!exportsIn(bad, "obs_module_load"));
	bad = makePe("obs_module_load");
	bad[0x3C] = 0xF0;
	bad[0x3D] = 0xFF;
	CHECK(!exportsIn(bad, "obs_module_load"));
	bad = makePe("obs_module_load");
	bad[0x400 + 24] = 0xFF; // NumberOfNames huge
	bad[0x400 + 25] = 0xFF;
	bad[0x400 + 26] = 0xFF;
	CHECK(!exportsIn(bad, "obs_module_load"));
	bad = makePe("obs_module_load");
	bad.resize(0x470); // the name is cut off
	CHECK(!exportsIn(bad, "obs_module_load"));
	std::vector<unsigned char> unterminated = makePe("obs_module_load");
	for (size_t i = 0x480; i < unterminated.size(); ++i) {
		unterminated[i] = 'a';
	}
	CHECK(!exportsIn(unterminated, "obs_module_load"));
	CHECK(!exportsIn({}, "obs_module_load"));
}

} // namespace

int main()
{
	testSharedList();
	testPluginSelection();
	testPlainMp4();
	testIniSet();
	testScripts();
	testBackups();
	testRecommendation();
	testTierVideo();
	testStudioImport();
	testNextStart();
	testTrigger();
	testRestartDecision();
	testPeExports();
	testWizardMenuItem();
	return CHECK_RESULT();
}
