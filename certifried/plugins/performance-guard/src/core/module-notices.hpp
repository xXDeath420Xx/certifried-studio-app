#pragma once

// Task 4.2 (ruling: option C), pure rules: the notice shown when a scene uses a module the person turned off in
// Tools > Plugin Manager. No OBS, no Qt: the module (src/modules.cpp) passes the Plugin Manager's own store
// (<plugin manager settings>/certifried-studio-app/plugin_manager/modules.json, PluginManager.cpp saveModules_), the
// loaded scene collection as JSON (the same shape OBS writes to basic/scenes/<collection>.json) and whether a type id is
// registered right now; everything here is unit tested (tests/module-notices-test.cpp).
//
// Why modules.json: OBS's Plugin Manager records, for each module, the source type ids it registered the last time it
// was loaded ("sources", the versioned ids of obs_enum_source_types). A module turned off no longer registers them, so
// that record is the only place that still knows which module a scene's source belongs to. It is what libobs itself is
// told at start (PluginManager::linkUnloadedModules_ -> obs_module_add_source). What it cannot know: a module that was
// turned off before it ever loaded in this app (its "sources" list is empty), and a plugin whose file was removed (not
// "turned off"). Core modules (all first-party OBS modules in 33.0.3) can never be turned off, so they never appear.

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace cf::guard {

// Input caps (both files come from disk or from other plugins' data: never trusted).
inline constexpr size_t kModulesJsonMaxBytes = 4u * 1024u * 1024u;
inline constexpr size_t kCollectionJsonMaxBytes = 64u * 1024u * 1024u;
inline constexpr size_t kModulesMax = 1024;            // modules.json entries read
inline constexpr size_t kSourceIdsPerModuleMax = 1024; // "sources" entries read per module
inline constexpr size_t kTypeIdMaxBytes = 256;         // longer ids are ignored
inline constexpr size_t kCollectionSourcesMax = 100000;
inline constexpr size_t kSceneItemsMax = 100000;   // scene and group items read in total
inline constexpr size_t kNoticeNameMaxBytes = 120; // scene and module names in a notice
inline constexpr size_t kNoticesMax = 200;         // notices per collection load

// A module the person turned off ("enabled": false) and the source type ids it registered when it last loaded.
struct DisabledModule {
	std::string name; // "display_name", else "module_name" (what Tools > Plugin Manager shows)
	std::vector<std::string> sourceIds;
};

// The turned-off modules in modules.json (a JSON array of objects). Anything else (not JSON, too big, wrong types) gives
// none: a module counts only with "enabled" a JSON false and a non-empty name; non-string ids are skipped.
std::vector<DisabledModule> disabledModules(const std::string &modulesJson);

// One scene and every source type id it uses: its own filters; each item's source ("id" and "versioned_id") and that
// source's filters; for a group item, the group's filters and its items' sources and filters. A scene used as a source
// inside another scene is not followed (that scene gets its own notices). Items are matched to sources by
// "source_uuid", else by "name" (collections from before OBS 30).
struct SceneUse {
	std::string scene;
	std::vector<std::string> typeIds; // in order of first use, no duplicates
};

// The scenes of a collection JSON: an object with a "sources" array and optionally a "groups" array (as OBS saves it;
// the module passes the live sources in the same shape). Scenes are the entries with "id" "scene", in their order.
// Not JSON, too big or the wrong shape gives none.
std::vector<SceneUse> sceneUses(const std::string &collectionJson);

// The brief's exact text: "Scene '<s>' uses <module>, which is turned off. Turn it back on in Tools → Plugin Manager."
// Names lose control characters (shown as a space) and are cut at kNoticeNameMaxBytes on a UTF-8 boundary ("...").
std::string disabledModuleNotice(const std::string &scene, const std::string &module);

// The notices for one collection load: one per (scene, module), scenes in order, modules in order of first use in the
// scene, at most kNoticesMax. A type id that is registered right now (isRegistered: its module is still loaded this
// session, e.g. turned off in Plugin Manager but OBS not restarted yet) never counts.
std::vector<std::string> disabledModuleNotices(const std::vector<SceneUse> &scenes,
					       const std::vector<DisabledModule> &modules,
					       const std::function<bool(const std::string &typeId)> &isRegistered);

// The text of the one non-blocking notice for a load: the first kNoticeLinesShown notices, one per line, then
// "And <n> more in this scene collection." when there are more. "" when there are none.
inline constexpr size_t kNoticeLinesShown = 5;
std::string disabledModuleNoticeText(const std::vector<std::string> &notices);

// Where OBS's Plugin Manager keeps modules.json (OBSApp.cpp: Locations/PluginManagerSettings, rule C07's folder name):
// <base>\certifried-studio-app\plugin_manager\modules.json. Portable mode always uses the default location; otherwise
// the configured one when that folder exists, else the default.
std::wstring pluginManagerModulesFile(const std::wstring &defaultLocation, const std::wstring &configuredLocation,
				      bool configuredExists, bool portable);

} // namespace cf::guard
