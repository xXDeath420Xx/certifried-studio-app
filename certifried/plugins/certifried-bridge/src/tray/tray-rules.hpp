#pragma once

// Pure rules for Studio's tray items (Task 2.7). No libobs, no Qt widgets: unit tested in tests/tray-rules-test.cpp.
//
//   tray.set {items:[{id, label, enabled}]}   Studio's tray menu (its separators already left out by the engine).
//   The app shows them in a "CertiFried Studio" submenu of its own tray menu, above Exit (tray-items.hpp). Studio's
//   "Quit" item is left out (ruling R9): the app's own Exit quits the app, Studio included. A click sends the
//   engine the event tray.click {id}.

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace cf {

struct TrayItem {
	std::string id;    // [A-Za-z0-9_-]{1,64}
	std::string label; // 1-200 bytes of UTF-8, no control characters
	bool enabled = true;
};

inline constexpr std::size_t kMaxTrayItems = 32;

// "" and the items to show (Quit left out) on success; else the reason (error 'bad_params'; nothing changes).
// Never throws.
std::string parseTraySet(const nlohmann::json &params, std::vector<TrayItem> &out);

// True for Studio's own "Quit" item, which the app never shows.
bool isStudioQuitItem(const TrayItem &item);

} // namespace cf
