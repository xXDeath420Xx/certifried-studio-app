#pragma once

// Studio's tray items in the app (Task 2.7). tray.set {items} (parsed by tray-rules.hpp, Studio's "Quit" already left
// out) fills a "CertiFried Studio" submenu:
//   - in the app's tray menu, just above Exit, when the main window has a QSystemTrayIcon (OBS makes one whenever
//     Windows has a notification area, also when the person hides the icon in Settings);
//   - else under Tools -> "CertiFried Studio".
// A click sends the engine tray.click {id}. While studio-engine is not running the submenu is greyed out (a click
// would reach no one). Qt thread only.

#include "tray/tray-rules.hpp"

#include <QPointer>

#include <functional>
#include <string>
#include <vector>

class QAction;
class QMenu;

namespace cf {

class TrayItems {
public:
	using Click = std::function<void(const std::string &id)>;

	explicit TrayItems(Click click);
	~TrayItems();
	TrayItems(const TrayItems &) = delete;
	TrayItems &operator=(const TrayItems &) = delete;

	// Replaces the submenu's items (made and placed at the first call).
	void set(const std::vector<TrayItem> &items);
	// Where the submenu is: "tray", "tools", or "" before the first set() (for the smoke test).
	const char *place() const;
	// False while studio-engine is not running.
	void setEngineRunning(bool running);
	// OBS_FRONTEND_EVENT_EXIT: takes the submenu out of the app's menus.
	void close();

private:
	void attach();

	Click click_;
	QPointer<QMenu> menu_;
	QPointer<QAction> separator_;   // ours, under the submenu in the tray menu
	QPointer<QAction> toolsAction_; // Tools -> CertiFried Studio, when there is no tray icon
	bool running_ = false;
	bool closed_ = false;
};

} // namespace cf
