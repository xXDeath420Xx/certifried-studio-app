#pragma once

// The "Performance" dock (Task 3.3, id certifried-performance): a green, amber or red status line, the current
// findings with their text, the fixes they point at (each a button with a one-line explanation; a fix that needs the
// outputs stopped says "Available after you stop." while live), the Windows checks with a button that opens the
// matching ms-settings: page (advice only: nothing is ever changed there), and a line about the PC and its live
// numbers. The sections are rebuilt only when what they show changes, so a button never moves under the cursor while
// the numbers tick. Qt UI thread only.

#include "fixes.hpp"
#include "monitor.hpp"
#include "plugin-rules.hpp"

#include <QPointer>
#include <QWidget>

#include <functional>
#include <memory>
#include <string>
#include <vector>

class QLabel;
class QVBoxLayout;

namespace cf::guard {

// Task 3.4: what the dock shows besides the monitor and the fixes. The graphics priority section appears only when
// offerElevation is true (elevation.hpp); its "Restart elevated" button is disabled while an output is busy
// (outputsBusyForReset) or a request is waiting for Windows. The plugins section is a one-line summary.
struct DockExtras {
	// Inputs of core/plugin-rules.hpp elevationOffer(); outputsBusyForReset() and installQueued() are asked at each
	// refresh (fix round 1, review I1/I3).
	GpuPriority priority = GpuPriority::Absent;
	bool renderLagSeen = false;
	bool elevated = false;
	bool splitTokenAdmin = false;
	bool restartPending = false;
	std::function<bool()> installQueued; // an update or rollback would start at this close
	std::string elevationMessage;        // the last attempt's result ("" for none)
	size_t thirdPartyPlugins = 0;
	std::vector<std::string> crashFlagged; // plugins named in recent crash logs (display names)
	std::function<void()> restartElevated;
	std::function<void()> showPlugins;
};

class StatusDock : public QWidget {
public:
	StatusDock(FixManager *fixes, QWidget *parent = nullptr);

	// A new monitor snapshot (null: refresh with the last one, e.g. after a fix or an output started/stopped).
	void update(const std::shared_ptr<const MonitorSnapshot> &snap);
	void setAutoOn(bool on);
	void setExtras(const DockExtras &extras);

private:
	void rebuildFindings();
	void rebuildFixes();
	void rebuildChecks();
	void rebuildElevation();
	void rebuildPlugins();
	void onFixButton(FixId fix, bool undo);

	FixManager *fixes_;
	std::shared_ptr<const MonitorSnapshot> snap_;
	bool autoOn_ = false;
	DockExtras extras_;
	std::string findingsSig_, fixesSig_, checksSig_, elevationSig_, pluginsSig_;

	QLabel *status_ = nullptr;
	QLabel *numbers_ = nullptr;
	QLabel *pc_ = nullptr;
	QLabel *auto_ = nullptr;
	QLabel *message_ = nullptr;
	QVBoxLayout *findings_ = nullptr;
	QVBoxLayout *fixesBox_ = nullptr;
	QVBoxLayout *checks_ = nullptr;
	QVBoxLayout *elevation_ = nullptr;
	QVBoxLayout *plugins_ = nullptr;
};

} // namespace cf::guard
