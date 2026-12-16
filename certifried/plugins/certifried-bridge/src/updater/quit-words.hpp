#pragma once

// When a downloaded update or a chosen rollback runs: as the app quits. With Settings > General > System Tray >
// "Closing the window keeps CertiFried Studio running in the tray" on (BasicWindow/CfCloseToTray, build rules T01-T05)
// and the tray icon on (BasicWindow/SysTrayEnabled, which rule T05 also needs), closing the window only hides it, so
// the updater's texts then name the ways to quit instead (wake-to-open final review, Important 2). Header-only, pure:
// unit tested in tests/quit-words-test.cpp; the plugin reads the two settings (updater.cpp closeHidesToTrayNow).

#include <string>

namespace cf {

// True when closing the window hides the app to the tray instead of quitting it.
inline bool closeHidesToTray(bool cfCloseToTray, bool sysTrayEnabled)
{
	return cfCloseToTray && sysTrayEnabled;
}

// "when you close <app>", or, when closing only hides it, "when you quit <app> (File > Exit, or Exit in the tray
// icon's menu)".
inline std::string whenItQuits(bool closeHides, const std::string &app)
{
	return closeHides ? "when you quit " + app + " (File > Exit, or Exit in the tray icon's menu)"
			  : "when you close " + app;
}

} // namespace cf
