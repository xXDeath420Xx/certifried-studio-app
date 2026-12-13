// Task 4.2 (ruling: option C): the notice when a scene uses a module turned off in Tools > Plugin Manager. The fixtures
// are a Plugin Manager store (modules.json, as PluginManager::saveModules_ writes it) and a scene collection (as OBS
// saves basic/scenes/<name>.json) in tests/fixtures/module-notices.

#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "check.hpp"
#include "module-notices.hpp"

using namespace cf::guard;

static std::string readFixture(const char *name)
{
	std::ifstream in(std::string(CF_MODULE_NOTICES_FIXTURES) + "/" + name, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

static bool has(const std::vector<std::string> &v, const std::string &s)
{
	return std::find(v.begin(), v.end(), s) != v.end();
}

static const std::string kArrow = "\xE2\x86\x92"; // U+2192, as in the brief's "Tools → Plugin Manager"

static std::string expected(const std::string &scene, const std::string &module)
{
	return "Scene '" + scene + "' uses " + module + ", which is turned off. Turn it back on in Tools " + kArrow +
	       " Plugin Manager.";
}

static void noticeText()
{
	CHECK(disabledModuleNotice("Main", "Move") ==
	      "Scene 'Main' uses Move, which is turned off. Turn it back on in Tools \xE2\x86\x92 Plugin Manager.");
	// Control characters (a newline would split a log line or a notice) become spaces; UTF-8 names stay.
	CHECK(disabledModuleNotice("A\nB\tC", "M\x01") == expected("A B C", "M "));
	CHECK(disabledModuleNotice("Szene \xC3\xBC", "Modul") == expected("Szene \xC3\xBC", "Modul"));
	// Long names are cut on a UTF-8 boundary: 119 ASCII bytes and a 2-byte character do not fit in 120.
	const std::string longScene = std::string(119, 'x') + "\xC3\xBC" + "tail";
	CHECK(disabledModuleNotice(longScene, "M") == expected(std::string(119, 'x') + "...", "M"));
	CHECK(disabledModuleNotice(std::string(120, 'y'), "M") == expected(std::string(120, 'y'), "M"));
}

static void modulesStore()
{
	const std::vector<DisabledModule> mods = disabledModules(readFixture("modules.json"));
	// Enabled modules (bridge, NDI) are not listed; a turned-off module without a display name goes by its file name.
	CHECK(mods.size() == 5);
	std::set<std::string> names;
	for (const DisabledModule &m : mods) {
		names.insert(m.name);
	}
	CHECK(names == std::set<std::string>({"Move", "obs-shaderfilter", "Gradient", "Unused", "Never loaded"}));
	for (const DisabledModule &m : mods) {
		if (m.name == "Move") {
			CHECK(m.sourceIds ==
			      std::vector<std::string>({"move_source_filter", "move_value_filter", "move_transition"}));
		}
		if (m.name == "Never loaded") {
			CHECK(m.sourceIds.empty());
		}
	}

	// Wrong shapes give nothing; only a JSON false turns a module off.
	CHECK(disabledModules("").empty());
	CHECK(disabledModules("not json").empty());
	CHECK(disabledModules("{\"module_name\":\"x\",\"enabled\":false}").empty()); // not an array
	CHECK(disabledModules("[{\"module_name\":\"x\",\"enabled\":\"false\",\"sources\":[\"a\"]}]").empty());
	CHECK(disabledModules("[{\"module_name\":\"x\",\"enabled\":0,\"sources\":[\"a\"]}]").empty());
	CHECK(disabledModules("[{\"module_name\":\"\",\"display_name\":\"\",\"enabled\":false,\"sources\":[\"a\"]}]")
		      .empty());
	CHECK(disabledModules("[{\"module_name\":5,\"enabled\":false,\"sources\":[\"a\"]}]").empty());
	CHECK(disabledModules("[1, \"x\", null]").empty());
	// Non-string and over-long ids are skipped, the rest kept; "sources" of the wrong type reads as none.
	{
		const std::string longId(kTypeIdMaxBytes + 1, 'i');
		const auto m = disabledModules("[{\"module_name\":\"x\",\"display_name\":7,\"enabled\":false,"
					       "\"sources\":[1,\"a\",{},\"" +
					       longId + "\",\"\",\"b\"]}]");
		CHECK(m.size() == 1 && m[0].name == "x" && m[0].sourceIds == std::vector<std::string>({"a", "b"}));
		const auto n = disabledModules("[{\"module_name\":\"x\",\"enabled\":false,\"sources\":\"a\"}]");
		CHECK(n.size() == 1 && n[0].sourceIds.empty());
	}
	// Caps: a file over kModulesJsonMaxBytes is not read; at most kModulesMax modules.
	{
		std::string big = "[{\"module_name\":\"x\",\"enabled\":false,\"sources\":[\"a\"]}";
		big += std::string(kModulesJsonMaxBytes, ' ') + "]";
		CHECK(disabledModules(big).empty());
		std::string many = "[";
		for (size_t i = 0; i < kModulesMax + 10; i++) {
			many += (i ? "," : "") + std::string("{\"module_name\":\"m") + std::to_string(i) +
				"\",\"enabled\":false,\"sources\":[\"a\"]}";
		}
		many += "]";
		CHECK(disabledModules(many).size() == kModulesMax);
	}
}

static void collection()
{
	const std::vector<SceneUse> scenes = sceneUses(readFixture("collection.json"));
	CHECK(scenes.size() == 3);
	if (scenes.size() != 3) {
		return;
	}
	CHECK(scenes[0].scene == "Main" && scenes[1].scene == "BRB" && scenes[2].scene == "Nested");
	// Main: the webcam and its filter, the shader source (its versioned id too), NDI; the item whose source is gone is
	// skipped; Shader BG twice is listed once.
	CHECK(scenes[0].typeIds == std::vector<std::string>({"dshow_input", "move_source_filter", "move_value_filter",
							     "shader_source", "shader_source_v2", "ndi_source"}));
	// BRB: the scene's own filter first, then the group, its item and that item's filter.
	CHECK(has(scenes[1].typeIds, "shader_filter") && has(scenes[1].typeIds, "group") &&
	      has(scenes[1].typeIds, "text_gdiplus_v3") && has(scenes[1].typeIds, "move_value_filter"));
	CHECK(scenes[1].typeIds.front() == "shader_filter");
	// An item kept only as a group backup ("group_item_backup": true) is not one of BRB's items.
	CHECK(!has(scenes[1].typeIds, "ndi_source"));
	// Nested: Main as a source is not followed; the item matched by name only (no source_uuid) is found.
	CHECK(has(scenes[2].typeIds, "gradient-source"));
	CHECK(!has(scenes[2].typeIds, "move_source_filter") && !has(scenes[2].typeIds, "shader_source"));

	// The live shape: scenes and groups in one "sources" array (obs_save_sources) reads the same.
	CHECK(sceneUses("{\"sources\":[{\"id\":\"group\",\"name\":\"G\",\"uuid\":\"g\",\"settings\":{\"items\":[{"
			"\"name\":\"S\",\"source_uuid\":\"s\"}]}},{\"id\":\"x_src\",\"name\":\"S\",\"uuid\":\"s\"},"
			"{\"id\":\"scene\",\"name\":\"Live\",\"uuid\":\"l\",\"settings\":{\"items\":[{\"name\":\"G\","
			"\"source_uuid\":\"g\"}]}}]}")
		      .at(0)
		      .typeIds == std::vector<std::string>({"group", "x_src"}));

	// Wrong shapes and wrong field types are skipped, never trusted.
	CHECK(sceneUses("").empty());
	CHECK(sceneUses("[]").empty());
	CHECK(sceneUses("{\"sources\":5}").empty());
	CHECK(sceneUses("{\"sources\":[{\"id\":\"scene\",\"name\":7}]}").empty()); // a scene needs a string name
	{
		const auto s =
			sceneUses("{\"sources\":[{\"id\":\"scene\",\"name\":\"S\",\"settings\":{\"items\":["
				  "5,{\"name\":3},{\"source_uuid\":[]},{\"name\":\"T\"}]},\"filters\":[1,{\"id\":2},"
				  "{\"id\":\"f\"}]},{\"id\":9,\"name\":\"U\"},{\"id\":\"t\",\"name\":\"T\","
				  "\"filters\":\"x\"}]}");
		CHECK(s.size() == 1 && s[0].typeIds == std::vector<std::string>({"f", "t"}));
	}
	// Over the size cap: not read.
	CHECK(sceneUses("{\"sources\":[{\"id\":\"scene\",\"name\":\"S\"}]," +
			std::string(kCollectionJsonMaxBytes, ' ') + "\"x\":1}")
		      .empty());
}

static void notices()
{
	const std::vector<SceneUse> scenes = sceneUses(readFixture("collection.json"));
	const std::vector<DisabledModule> mods = disabledModules(readFixture("modules.json"));
	// gradient-source is registered right now (turned off this session, OBS not restarted yet): no notice.
	const auto registered = [](const std::string &id) {
		return id == "gradient-source" || id == "dshow_input" || id == "text_gdiplus_v3" || id == "group";
	};
	const std::vector<std::string> got = disabledModuleNotices(scenes, mods, registered);
	// One per (scene, module): Main uses Move (two filters, one notice) and obs-shaderfilter (one source in two items, found by its
	// versioned id); BRB uses obs-shaderfilter (its own filter) and Move (a filter on a source in a group). NDI is on;
	// Unused is used nowhere; Nested has only a registered type and a scene.
	const std::vector<std::string> want = {expected("Main", "Move"), expected("Main", "obs-shaderfilter"),
					       expected("BRB", "obs-shaderfilter"), expected("BRB", "Move")};
	CHECK(got == want);

	// Nothing turned off, or every type registered: nothing.
	CHECK(disabledModuleNotices(scenes, {}, registered).empty());
	CHECK(disabledModuleNotices(scenes, mods, [](const std::string &) { return true; }).empty());

	// The same id claimed by two turned-off modules names the first.
	{
		const std::vector<DisabledModule> two = {{"First", {"x"}}, {"Second", {"x"}}};
		const auto n = disabledModuleNotices({{"S", {"x"}}}, two, [](const std::string &) { return false; });
		CHECK(n == std::vector<std::string>({expected("S", "First")}));
	}
	// At most kNoticesMax.
	{
		std::vector<SceneUse> many;
		for (size_t i = 0; i < kNoticesMax + 5; i++) {
			many.push_back({"S" + std::to_string(i), {"x"}});
		}
		CHECK(disabledModuleNotices(many, {{"M", {"x"}}}, [](const std::string &) { return false; }).size() ==
		      kNoticesMax);
	}

	// The one notice shown: up to kNoticeLinesShown lines, then how many more.
	CHECK(disabledModuleNoticeText({}).empty());
	CHECK(disabledModuleNoticeText(want) == want[0] + "\n" + want[1] + "\n" + want[2] + "\n" + want[3]);
	std::vector<std::string> seven;
	for (int i = 0; i < 7; i++) {
		seven.push_back(expected("S" + std::to_string(i), "M"));
	}
	const std::string text = disabledModuleNoticeText(seven);
	CHECK(text.find(seven[4]) != std::string::npos && text.find(seven[5]) == std::string::npos);
	const std::string tail = "\nAnd 2 more in this scene collection.";
	CHECK(text.size() > tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0);
}

// The CI smoke test's fixture (certifried/tests/smoke/fixture, checked by checks.mjs moduleNoticeCheck): its scene uses
// the turned-off "CF Smoke Off" three times (two sources of it); one notice.
static void smokeFixture()
{
	auto read = [](const char *rel) {
		std::ifstream in(std::string(CF_SMOKE_FIXTURE_CONFIG) + "/" + rel, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	};
	const auto got = disabledModuleNotices(sceneUses(read("basic/scenes/Smoke.json")),
					       disabledModules(read("plugin_manager/modules.json")),
					       [](const std::string &id) { return id == "color_source_v3"; });
	CHECK(got == std::vector<std::string>({expected("Scene", "CF Smoke Off")}));
}

static void storeLocation()
{
	const std::wstring def = L"C:\\Users\\me\\AppData\\Roaming";
	const std::wstring tail = L"\\certifried-studio-app\\plugin_manager\\modules.json";
	CHECK(pluginManagerModulesFile(def, L"", false, false) == def + tail);
	CHECK(pluginManagerModulesFile(def, L"D:\\Settings", true, false) == L"D:\\Settings" + tail);
	CHECK(pluginManagerModulesFile(def, L"D:\\Settings\\", true, false) == L"D:\\Settings" + tail);
	CHECK(pluginManagerModulesFile(def, L"D:\\Settings", false, false) == def + tail); // the folder is gone
	CHECK(pluginManagerModulesFile(L"E:\\App\\config", L"D:\\Settings", true, true) ==
	      L"E:\\App\\config" + tail); // portable: always the default
	CHECK(pluginManagerModulesFile(L"", L"", false, false).empty());
}

int main()
{
	noticeText();
	modulesStore();
	collection();
	notices();
	smokeFixture();
	storeLocation();
	return CHECK_RESULT();
}
