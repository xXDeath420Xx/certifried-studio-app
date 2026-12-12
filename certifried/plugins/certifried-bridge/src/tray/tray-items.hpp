#pragma once

// Studio's tray items in the app (Task 2.7). tray.set {items} (parsed by tray-rules.hpp, Studio's "Quit" already left
// out) fills a "CertiFried Studio" submenu:
//   - in the app's tray menu, just above Exit, when the main window has a QSystemTrayIcon (OBS makes one whenever
//     Windows has a notification area, also when the person hides the icon in Settings);
//   - else in Tools -> "CertiFried Studio", the one submenu the bridge shares (it also holds the websocket switch,
//     Task 2.11): Studio's items go at its top, above a separator, and only they are replaced or greyed out.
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

	// `toolsMenu` gives the shared Tools -> "CertiFried Studio" submenu (made on first use; may give nullptr).
	TrayItems(Click click, std::function<QMenu *()> toolsMenu);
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
	std::function<QMenu *()> toolsMenu_;
	QPointer<QMenu> menu_;                     // ours, in the tray menu
	QPointer<QAction> separator_;              // ours, under the submenu in the tray menu
	QPointer<QMenu> host_;                     // the shared Tools submenu, when there is no tray icon (not ours)
	QPointer<QAction> hostSeparator_;          // ours, under Studio's items in host_
	std::vector<QPointer<QAction>> hostItems_; // ours, Studio's items in host_
	bool running_ = false;
	bool closed_ = false;
};

} // namespace cf
