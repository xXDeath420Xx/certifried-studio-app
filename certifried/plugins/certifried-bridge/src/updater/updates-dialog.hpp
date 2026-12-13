#pragma once

// Tools -> "CertiFried updates…": channel, check now, status, roll back, releases page, and (Task 4.3) the one-time
// "Remove the older CertiFried Studio?" with Remove or Keep, shown only as retire-rules.hpp retireOffer allows.

#include <QDialog>

#include <functional>

class QComboBox;
class QFrame;
class QLabel;
class QPushButton;

namespace cf {

class Updater;

class UpdatesDialog : public QDialog {
	Q_OBJECT

public:
	// electronRemoved: called after the older Electron Studio's uninstaller was started (the plugin then puts the
	// certifried-studio links back on this app once it is gone).
	UpdatesDialog(Updater *updater, QWidget *parent = nullptr, std::function<void()> electronRemoved = {});

private:
	void refreshRollback();
	void onRollback();
	void refreshRetire();
	void onRetireRemove();
	void onRetireKeep();

	Updater *updater_;
	std::function<void()> electronRemoved_;
	QComboBox *channel_;
	QLabel *status_;
	QPushButton *rollback_;
	QFrame *retire_;
};

} // namespace cf
