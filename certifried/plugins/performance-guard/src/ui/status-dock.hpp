#pragma once

// The "Performance" dock (Task 3.3, id certifried-performance): a green, amber or red status line, the current
// findings with their text, the fixes they point at (each a button with a one-line explanation; a fix that needs the
// outputs stopped says "Available after you stop." while live), the Windows checks with a button that opens the
// matching ms-settings: page (advice only: nothing is ever changed there), and a line about the PC and its live
// numbers. The sections are rebuilt only when what they show changes, so a button never moves under the cursor while
// the numbers tick. Qt UI thread only.

#include "fixes.hpp"
#include "monitor.hpp"

#include <QPointer>
#include <QWidget>

#include <memory>
#include <string>

class QLabel;
class QVBoxLayout;

namespace cf::guard {

class StatusDock : public QWidget {
public:
	StatusDock(FixManager *fixes, QWidget *parent = nullptr);

	// A new monitor snapshot (null: refresh with the last one, e.g. after a fix or an output started/stopped).
	void update(const std::shared_ptr<const MonitorSnapshot> &snap);
	void setAutoOn(bool on);

private:
	void rebuildFindings();
	void rebuildFixes();
	void rebuildChecks();
	void onFixButton(FixId fix, bool undo);

	FixManager *fixes_;
	std::shared_ptr<const MonitorSnapshot> snap_;
	bool autoOn_ = false;
	std::string findingsSig_, fixesSig_, checksSig_;

	QLabel *status_ = nullptr;
	QLabel *numbers_ = nullptr;
	QLabel *pc_ = nullptr;
	QLabel *auto_ = nullptr;
	QLabel *message_ = nullptr;
	QVBoxLayout *findings_ = nullptr;
	QVBoxLayout *fixesBox_ = nullptr;
	QVBoxLayout *checks_ = nullptr;
};

} // namespace cf::guard
