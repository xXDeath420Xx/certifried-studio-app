#include "updates-dialog.hpp"

#include "updater.hpp"

#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

namespace cf {

UpdatesDialog::UpdatesDialog(Updater *updater, QWidget *parent) : QDialog(parent), updater_(updater)
{
	setWindowTitle(QStringLiteral("CertiFried updates"));
	setAttribute(Qt::WA_DeleteOnClose);

	auto *version = new QLabel(QStringLiteral("Installed version: %1")
					   .arg(QString::fromStdString(formatVersion(updater->currentVersion()))),
				   this);

	channel_ = new QComboBox(this);
	channel_->addItem(QStringLiteral("Stable"), static_cast<int>(Channel::Stable));
	channel_->addItem(QStringLiteral("Beta (early builds)"), static_cast<int>(Channel::Beta));
	channel_->setCurrentIndex(updater->channel() == Channel::Beta ? 1 : 0);

	auto *form = new QFormLayout();
	form->addRow(QStringLiteral("Update channel:"), channel_);

	status_ = new QLabel(updater->status(), this);
	status_->setWordWrap(true);
	status_->setTextInteractionFlags(Qt::TextSelectableByMouse);

	auto *checkNow = new QPushButton(QStringLiteral("Check now"), this);
	rollback_ = new QPushButton(this);
	auto *releases = new QPushButton(QStringLiteral("Open releases page"), this);

	auto *buttons = new QHBoxLayout();
	buttons->addWidget(checkNow);
	buttons->addWidget(rollback_);
	buttons->addStretch(1);
	buttons->addWidget(releases);

	auto *close = new QDialogButtonBox(QDialogButtonBox::Close, this);

	auto *layout = new QVBoxLayout(this);
	layout->addWidget(version);
	layout->addLayout(form);
	layout->addWidget(status_);
	layout->addLayout(buttons);
	layout->addWidget(close);

	connect(channel_, &QComboBox::currentIndexChanged, this,
		[this](int) { updater_->setChannel(static_cast<Channel>(channel_->currentData().toInt())); });
	connect(checkNow, &QPushButton::clicked, updater_, &Updater::checkNow);
	connect(rollback_, &QPushButton::clicked, this, &UpdatesDialog::onRollback);
	connect(releases, &QPushButton::clicked, this,
		[]() { QDesktopServices::openUrl(QUrl(Updater::releasesPageUrl())); });
	connect(close, &QDialogButtonBox::rejected, this, &QDialog::close);
	connect(updater_, &Updater::statusChanged, this, [this](const QString &text) {
		status_->setText(text);
		refreshRollback();
	});

	refreshRollback();
	setMinimumWidth(460);
}

void UpdatesDialog::refreshRollback()
{
	const auto target = updater_->rollbackVersion();
	if (target) {
		rollback_->setVisible(true);
		rollback_->setText(
			QStringLiteral("Roll back to %1").arg(QString::fromStdString(formatVersion(*target))));
		rollback_->setToolTip(QString());
		rollback_->setEnabled(!updater_->rollbackRequested());
		return;
	}
	// Only installers older than the rollback minimum are kept: say why there is no rollback.
	const bool blocked = updater_->rollbackOnlyBelowMinimum();
	rollback_->setVisible(blocked);
	if (blocked) {
		const QString min = QString::fromStdString(formatVersion(updater_->rollbackMinimum()));
		rollback_->setText(QStringLiteral("Can't roll back below %1").arg(min));
		rollback_->setToolTip(
			updater_->allUsersInstall()
				? QStringLiteral("Installers older than %1 can't install for all users, so "
						 "they are not offered for rollback.")
					  .arg(min)
				: QStringLiteral("Installers older than %1 can't back up your settings "
						 "safely, so they are not offered for rollback.")
					  .arg(min));
		rollback_->setEnabled(false);
	}
}

void UpdatesDialog::onRollback()
{
	const auto target = updater_->rollbackVersion();
	if (!target) {
		return;
	}

	const QString v = QString::fromStdString(formatVersion(*target));
	const auto answer =
		QMessageBox::question(this, QStringLiteral("Roll back"),
				      QStringLiteral("Roll back to %1 when you close CertiFried Studio?").arg(v));
	if (answer != QMessageBox::Yes) {
		return;
	}

	updater_->requestRollback();
	refreshRollback();
}

} // namespace cf
