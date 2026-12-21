#include "tray.hpp"

#include "listener-rules.hpp"
#include "wake-log.hpp"

#include <shellapi.h>

#include <cwchar>

namespace cfwake {

namespace {

constexpr UINT kIconId = 1;
enum MenuId : UINT { kIdOpenNow = 1, kIdStopUntilSignIn, kIdTurnOff };

NOTIFYICONDATAW baseData(HWND owner)
{
	NOTIFYICONDATAW d{};
	d.cbSize = sizeof(d);
	d.hWnd = owner;
	d.uID = kIconId;
	return d;
}

void copyText(wchar_t *dest, std::size_t capacity, const std::wstring &text)
{
	wcsncpy_s(dest, capacity, text.c_str(), _TRUNCATE);
}

} // namespace

Tray::Tray(HWND owner, UINT callbackMessage, HICON icon) : owner_(owner), callbackMessage_(callbackMessage), icon_(icon)
{
}

Tray::~Tray()
{
	hide();
}

bool Tray::add()
{
	NOTIFYICONDATAW d = baseData(owner_);
	d.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
	d.uCallbackMessage = callbackMessage_;
	d.hIcon = icon_;
	copyText(d.szTip, ARRAYSIZE(d.szTip), tip_);
	if (!Shell_NotifyIconW(NIM_ADD, &d)) {
		// NIM_ADD can time out while Explorer is busy and still add the icon; every later NIM_ADD then fails because
		// it exists, and the icon would never be hidden again. If a modify works, the icon is there.
		if (!Shell_NotifyIconW(NIM_MODIFY, &d)) {
			return false;
		}
	}
	d.uVersion = NOTIFYICON_VERSION_4;
	Shell_NotifyIconW(NIM_SETVERSION, &d);
	return true;
}

void Tray::show(const std::string &tooltip)
{
	const std::wstring tip = toWide(tooltip);
	if (shown_ && tip == tip_) {
		return;
	}
	tip_ = tip;
	if (shown_) {
		NOTIFYICONDATAW d = baseData(owner_);
		d.uFlags = NIF_TIP | NIF_SHOWTIP;
		copyText(d.szTip, ARRAYSIZE(d.szTip), tip_);
		Shell_NotifyIconW(NIM_MODIFY, &d);
		return;
	}
	shown_ = add();
	if (!shown_ && !addFailLogged_) {
		addFailLogged_ = true; // tried again at every poll; said once
		logLine("tray: the icon could not be added (the notification area is not there yet)");
	} else if (shown_ && addFailLogged_) {
		addFailLogged_ = false; // a later failure is said again
		logLine("tray: the icon is there now");
	}
}

void Tray::hide()
{
	if (!shown_) {
		return;
	}
	NOTIFYICONDATAW d = baseData(owner_);
	Shell_NotifyIconW(NIM_DELETE, &d);
	shown_ = false;
}

void Tray::notifyCouldNotOpen()
{
	if (!shown_) {
		return; // a Studio runs (the icon is hidden): the log has it
	}
	NOTIFYICONDATAW d = baseData(owner_);
	d.uFlags = NIF_INFO;
	d.dwInfoFlags = NIIF_WARNING;
	copyText(d.szInfoTitle, ARRAYSIZE(d.szInfoTitle), toWide(kNoticeCouldNotOpen));
	copyText(d.szInfo, ARRAYSIZE(d.szInfo), toWide(kNoticeSeeLog));
	Shell_NotifyIconW(NIM_MODIFY, &d);
}

void Tray::onTaskbarCreated()
{
	if (shown_) {
		shown_ = add();
	}
}

TrayCommand Tray::onCallback(WPARAM wParam, LPARAM lParam)
{
	(void)wParam;
	// NOTIFYICON_VERSION_4: the event is LOWORD(lParam); the menu's place is in wParam (x, y).
	const UINT event = LOWORD(lParam);
	if (event != WM_CONTEXTMENU && event != NIN_SELECT && event != NIN_KEYSELECT) {
		return TrayCommand::None;
	}
	POINT at{};
	GetCursorPos(&at);
	return popupMenu(at);
}

TrayCommand Tray::popupMenu(POINT at)
{
	HMENU menu = CreatePopupMenu();
	if (!menu) {
		return TrayCommand::None;
	}
	AppendMenuW(menu, MF_STRING, kIdOpenNow, toWide(kMenuOpenNow).c_str());
	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(menu, MF_STRING, kIdStopUntilSignIn, toWide(kMenuStopUntilSignIn).c_str());
	AppendMenuW(menu, MF_STRING, kIdTurnOff, toWide(kMenuTurnOff).c_str());
	// The menu closes when the owner loses focus only if it is the foreground window first (KB135788).
	SetForegroundWindow(owner_);
	const UINT chosen = static_cast<UINT>(TrackPopupMenuEx(
		menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, at.x, at.y, owner_, nullptr));
	PostMessageW(owner_, WM_NULL, 0, 0);
	DestroyMenu(menu);
	switch (chosen) {
	case kIdOpenNow:
		return TrayCommand::OpenNow;
	case kIdStopUntilSignIn:
		return TrayCommand::StopUntilSignIn;
	case kIdTurnOff:
		return TrayCommand::TurnOff;
	default:
		return TrayCommand::None;
	}
}

} // namespace cfwake
