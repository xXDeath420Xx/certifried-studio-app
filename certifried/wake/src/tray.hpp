#pragma once

// certifried-wake.exe's notification-area icon (Shell_NotifyIcon): shown only while the listener may listen (neither
// Studio runs), so the mic is never listened to without the owner seeing it. Its menu turns it off in one click. The
// words are listener-rules.hpp's (Global Constraints). Main (window) thread only.

#include <windows.h>

#include <string>

namespace cfwake {

enum class TrayCommand { None, OpenNow, StopUntilSignIn, TurnOff };

class Tray {
public:
	// owner: the listener's hidden window; callbackMessage: what the icon sends it (WM_APP + n).
	Tray(HWND owner, UINT callbackMessage, HICON icon);
	~Tray();
	Tray(const Tray &) = delete;
	Tray &operator=(const Tray &) = delete;

	// Adds the icon, or updates its tooltip (UTF-8).
	void show(const std::string &tooltip);
	void hide();
	bool shown() const { return shown_; }
	// "Couldn't open CertiFried Studio" as a notification from the icon (only while it shows).
	void notifyCouldNotOpen();
	// Explorer restarted ("TaskbarCreated"): the icon is added again when it was showing.
	void onTaskbarCreated();
	// The icon's callback: returns the menu command chosen, if this message opened the menu.
	TrayCommand onCallback(WPARAM wParam, LPARAM lParam);

private:
	bool add();
	TrayCommand popupMenu(POINT at);

	HWND owner_;
	UINT callbackMessage_;
	HICON icon_;
	bool shown_ = false;
	bool addFailLogged_ = false;
	std::wstring tip_;
};

} // namespace cfwake
