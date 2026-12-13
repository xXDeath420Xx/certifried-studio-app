#pragma once

// Task 4.2 (ruling: option C): when a scene collection has loaded, a scene that uses a module the person turned off in
// Tools > Plugin Manager gets the notice "Scene '<s>' uses <module>, which is turned off. Turn it back on in
// Tools → Plugin Manager." (rules in core/module-notices.hpp). Nothing is turned on or off here.
//
// Only non-core modules can be turned off in OBS 33.0.3: every first-party OBS module is a core module, which the
// Plugin Manager never lists (PluginManager.cpp:42) and libobs never skips (obs-module.c:502). So the notice is about
// third-party plugins the person turned off.
//
// Qt UI thread only (OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED).

#include <string>

namespace cf::guard {

// Reads the Plugin Manager's modules.json and the loaded collection (obs_save_sources, the shape OBS saves), logs one
// "[performance-guard] module notice: <text>" line per notice, and returns the text of the one notice to show ("" when
// there is none or nothing could be read).
std::string checkDisabledModules();

} // namespace cf::guard
