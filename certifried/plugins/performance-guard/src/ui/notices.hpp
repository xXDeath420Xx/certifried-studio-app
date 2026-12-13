#pragma once

// Notices (Task 3.3): non-modal, one per finding id per 10 minutes (NoticeLimiter), never taking focus from a game.
// A notice goes to the Windows notification area through OBS's own tray icon when it is shown (a Windows toast:
// it never takes focus and Windows holds it back while a full-screen game runs). Without a tray icon it is a small
// frameless note in the corner of the main window that is shown without activation, does not accept focus, is not
// "always on top" (so it never covers a game) and closes itself after 10 s. Info findings stay in the dock only.
// Qt UI thread only.

#include "fix-rules.hpp"

#include <QPointer>

#include <string>
#include <vector>

class QMainWindow;

namespace cf::guard {

class Notices {
public:
	explicit Notices(QMainWindow *main) : main_(main) {}
	// Each sample's findings; nowSeconds is the monitor's steady clock.
	void post(const std::vector<Finding> &findings, double nowSeconds);
	// Task 4.2: one notice with plain text (the disabled-module notice after a scene collection loads), shown the same
	// non-blocking way, titled "CertiFried Studio", without the Performance dock hint and without the limiter. A text
	// longer than a Windows tray message holds (255 characters) goes to the corner note while the main window shows.
	void showText(const std::string &text);

private:
	void show(const Finding &f);
	QPointer<QMainWindow> main_;
	NoticeLimiter limiter_;
};

} // namespace cf::guard
