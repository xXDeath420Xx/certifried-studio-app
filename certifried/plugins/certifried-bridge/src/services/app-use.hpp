#pragma once

// What the app's picture is used for right now. Everything that costs graphics power for a picture asks for it (the Veyra
// source, plugins/veyra-source src/core/rest-gate.hpp), so nothing works for nobody:
//   goingOut  something takes the picture: the owner's callback says so (an output runs or a stream is being prepared), or an
//             output is about to start (starting())
//   onScreen  a picture of the app can be seen: a widget of OBS's class OBSQTDisplay (the previews, projectors, the pictures in
//             properties and filter windows) is visible, in a window that is not minimised and not on another virtual desktop,
//             and Windows has not turned the monitors off
// plugin-main.cpp publishes both: the proc certifried_app_use and the global signal certifried_app_use_changed.
//
// It looks twice a second, and at once when the main window is shown, hidden, minimised or restored and when look() is
// called. While a picture is visible one check of that one widget is enough; the list of all widgets is searched only when
// none is. Qt thread only. No libobs: tests/app-use-test.cpp.

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <chrono>
#include <functional>

namespace cf {

class AppUse : public QObject {
public:
	struct State {
		bool goingOut = false;
		bool onScreen = false;
		bool operator==(const State &o) const { return goingOut == o.goingOut && onScreen == o.onScreen; }
	};
	static constexpr std::chrono::milliseconds kEvery{500};
	// An output that was announced counts this long before it has to be active (a stream connects first).
	static constexpr std::chrono::seconds kStartingFor{10};

	// `goingOut` is asked at every look; `changed` gets every new state (the first one is "neither"). mainWindow may be null.
	AppUse(QWidget *mainWindow, std::function<bool()> goingOut, std::function<void(const State &)> changed);
	~AppUse() override;

	void look();
	void starting(); // an output is about to start: it counts from now on
	const State &state() const { return state_; }

	// Whether Windows says the monitors are on (dimmed counts as on; true until it says anything). Tests set it.
	static bool displayOn();
	static void setDisplayOn(bool on);

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	bool anyOnScreen();

	QPointer<QWidget> mainWindow_;
	std::function<bool()> goingOut_;
	std::function<void(const State &)> changed_;
	QTimer timer_;
	QPointer<QWidget> seen_; // the display found last: nearly always the main window's preview
	std::chrono::steady_clock::time_point startingUntil_{};
	State state_;
	void *power_ = nullptr; // HPOWERNOTIFY
};

} // namespace cf
