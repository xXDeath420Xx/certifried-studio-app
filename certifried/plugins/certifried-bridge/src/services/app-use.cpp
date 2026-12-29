#include "services/app-use.hpp"

#include <QApplication>
#include <QEvent>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <powrprof.h>

#include <atomic>
#include <cstring>

namespace cf {

namespace {

std::atomic<bool> g_displayOn{true};

// GUID_SESSION_DISPLAY_STATUS (winnt.h): the display of this session; its data is a DWORD, 0 = off.
constexpr GUID kSessionDisplayStatus = {0x2b84c20e, 0xad23, 0x4ddf, {0x93, 0xdb, 0x05, 0xff, 0xbd, 0x7e, 0xfc, 0xa5}};

// A thread of Windows' own. It only sets the flag; the next look sees it.
ULONG CALLBACK onPowerSetting(PVOID, ULONG type, PVOID setting)
{
	const auto *s = static_cast<const POWERBROADCAST_SETTING *>(setting);
	if (type == PBT_POWERSETTINGCHANGE && s && IsEqualGUID(s->PowerSetting, kSessionDisplayStatus) &&
	    s->DataLength >= sizeof(DWORD)) {
		DWORD value = 0;
		std::memcpy(&value, s->Data, sizeof(value));
		g_displayOn = value != 0;
	}
	return ERROR_SUCCESS;
}

// On another virtual desktop (or hidden by Windows itself): there, but nobody sees it.
bool cloaked(QWidget *window)
{
	DWORD value = 0;
	return SUCCEEDED(DwmGetWindowAttribute(reinterpret_cast<HWND>(window->winId()), DWMWA_CLOAKED, &value,
					       sizeof(value))) &&
	       value != 0;
}

bool onScreen(QWidget *display)
{
	if (!display || !display->isVisible()) {
		return false;
	}
	QWidget *window = display->window();
	return !window->isMinimized() && !cloaked(window);
}

} // namespace

bool AppUse::displayOn()
{
	return g_displayOn.load();
}

void AppUse::setDisplayOn(bool on)
{
	g_displayOn = on;
}

AppUse::AppUse(QWidget *mainWindow, std::function<bool()> goingOut, std::function<void(const State &)> changed)
	: mainWindow_(mainWindow), goingOut_(std::move(goingOut)), changed_(std::move(changed))
{
	// Windows calls back with the current value at once. Without the answer the monitors count as on.
	DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS params{onPowerSetting, nullptr};
	HPOWERNOTIFY handle = nullptr;
	if (PowerSettingRegisterNotification(&kSessionDisplayStatus, DEVICE_NOTIFY_CALLBACK, &params, &handle) ==
	    ERROR_SUCCESS) {
		power_ = handle;
	}
	if (mainWindow_) {
		mainWindow_->installEventFilter(this);
	}
	timer_.setInterval(kEvery);
	connect(&timer_, &QTimer::timeout, this, &AppUse::look);
	timer_.start();
}

AppUse::~AppUse()
{
	if (power_) {
		PowerSettingUnregisterNotification(static_cast<HPOWERNOTIFY>(power_));
	}
}

bool AppUse::eventFilter(QObject *watched, QEvent *event)
{
	switch (event->type()) {
	case QEvent::Show:
	case QEvent::Hide:
	case QEvent::WindowStateChange:
		// After the event: the window has its new state then.
		QMetaObject::invokeMethod(this, &AppUse::look, Qt::QueuedConnection);
		break;
	default:
		break;
	}
	return QObject::eventFilter(watched, event);
}

bool AppUse::anyOnScreen()
{
	if (!displayOn()) {
		return false;
	}
	if (onScreen(seen_)) {
		return true;
	}
	for (QWidget *w : QApplication::allWidgets()) {
		if (w->inherits("OBSQTDisplay") && onScreen(w)) {
			seen_ = w;
			return true;
		}
	}
	return false;
}

void AppUse::look()
{
	// Nothing may escape into Qt's event loop (that would end OBS).
	try {
		State now;
		now.goingOut = std::chrono::steady_clock::now() < startingUntil_ || (goingOut_ && goingOut_());
		now.onScreen = anyOnScreen();
		if (!(now == state_)) {
			state_ = now;
			if (changed_) {
				changed_(now);
			}
		}
	} catch (...) {
	}
}

void AppUse::starting()
{
	startingUntil_ = std::chrono::steady_clock::now() + kStartingFor;
	look();
}

} // namespace cf
