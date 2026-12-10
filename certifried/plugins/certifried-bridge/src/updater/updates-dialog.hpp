#pragma once

// Tools -> "CertiFried updates…": channel, check now, status, roll back, releases page.

#include <QDialog>

class QComboBox;
class QLabel;
class QPushButton;

namespace cf {

class Updater;

class UpdatesDialog : public QDialog {
	Q_OBJECT

public:
	UpdatesDialog(Updater *updater, QWidget *parent = nullptr);

private:
	void refreshRollback();
	void onRollback();

	Updater *updater_;
	QComboBox *channel_;
	QLabel *status_;
	QPushButton *rollback_;
};

} // namespace cf
