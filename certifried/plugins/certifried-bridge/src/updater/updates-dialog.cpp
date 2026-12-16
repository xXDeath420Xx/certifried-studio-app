#include "updates-dialog.hpp"

#include "electron-retire.hpp"
#include "quit-words.hpp"
#include "retire-rules.hpp"
#include "updater.hpp"

#include <obs-module.h>

#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

namespace cf {

namespace {

// The Electron app is kept and maintained next to this one (owner, 2026-12-15), so it is never called "older".
constexpr const char *kRetireTitle = "Remove the other CertiFried Studio app?";

// A Qt slot body: nothing may escape into Qt's event loop.
template<typename F> void guarded(const char *what, F &&f)
{
	try {
		f();
	} catch (...) {
		blog(LOG_WARNING, "[certifried-bridge] updates dialog: %s failed (unexpected error)", what);
	}
}

} // namespace

UpdatesDialog::UpdatesDialog(Updater *updater, QWidget *parent, std::function<void()> electronRemoved)
	: QDialog(parent),
	  updater_(updater),
	  electronRemoved_(std::move(electronRemoved))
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

	// Task 4.3: the one-time offer to remove the older Electron Studio (hidden unless retireOffer says Show).
	retire_ = new QFrame(this);
	retire_->setFrameShape(QFrame::StyledPanel);
	// Hidden until refreshRetire() says Show: if anything goes wrong on the way, the offer stays hidden (fails closed).
	retire_->setVisible(false);
	auto *retireTitle = new QLabel(QStringLiteral("<b>%1</b>").arg(QString::fromUtf8(kRetireTitle)), retire_);
	auto *retireText = new QLabel(
		QStringLiteral("CertiFried Studio for your own OBS is also installed. This app does everything it does, "
			       "so you may not need both. Remove uninstalls CertiFried Studio for your own OBS from this PC; "
			       "its settings folder stays, and you can install it again from certifriedmultitool.com at any "
			       "time. Keep leaves it installed. Either way, you won't be asked again."),
		retire_);
	retireText->setWordWrap(true);
	auto *removeOld = new QPushButton(QStringLiteral("Remove"), retire_);
	auto *keepOld = new QPushButton(QStringLiteral("Keep"), retire_);
	auto *retireButtons = new QHBoxLayout();
	retireButtons->addStretch(1);
	retireButtons->addWidget(removeOld);
	retireButtons->addWidget(keepOld);
	auto *retireLayout = new QVBoxLayout(retire_);
	retireLayout->addWidget(retireTitle);
	retireLayout->addWidget(retireText);
	retireLayout->addLayout(retireButtons);

	auto *layout = new QVBoxLayout(this);
	layout->addWidget(retire_);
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
		// A check may just have seen this version published as stable.
		guarded("the older-app offer", [this]() { refreshRetire(); });
	});
	connect(removeOld, &QPushButton::clicked, this, [this]() { guarded("Remove", [this]() { onRetireRemove(); }); });
	connect(keepOld, &QPushButton::clicked, this, [this]() { guarded("Keep", [this]() { onRetireKeep(); }); });

	refreshRollback();
	guarded("the older-app offer", [this]() { refreshRetire(); });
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

void UpdatesDialog::refreshRetire()
{
	retire_->setVisible(false); // fails closed if anything below throws
	const bool stable = updater_->runningIsStable();
	const RetireAnswer answer = updater_->electronRetireAnswer();
	// The registry is read only when the answer could still be Show.
	const bool installed = stable && answer == RetireAnswer::None && !findElectronUninstaller().empty();
	retire_->setVisible(retireOffer(stable, answer, installed) == RetireOffer::Show);
}

// Runs the older app's uninstaller only now, after the click, and never while that app runs (it is quit from its tray).
void UpdatesDialog::onRetireRemove()
{
	const QString title = QString::fromUtf8(kRetireTitle);
	switch (startElectronUninstall()) {
	case RetireStart::Started:
		updater_->setElectronRetireAnswer(RetireAnswer::Removed);
		retire_->setVisible(false);
		if (electronRemoved_) {
			electronRemoved_();
		}
		QMessageBox::information(this, title,
					 QStringLiteral("CertiFried Studio for your own OBS is being removed in the background. "
							"Its settings folder stays where it was."));
		break;
	case RetireStart::Running:
		QMessageBox::information(this, title,
					 QStringLiteral("CertiFried Studio for your own OBS is running, so it was not removed. "
							"Quit it from its tray icon (right-click it, then Quit), then click "
							"Remove again."));
		break;
	case RetireStart::NotInstalled:
		retire_->setVisible(false);
		QMessageBox::information(this, title, QStringLiteral("CertiFried Studio for your own OBS is no longer installed."));
		break;
	case RetireStart::Failed:
	default:
		// Nothing is remembered, so the offer stays for another try.
		QMessageBox::warning(this, title,
				     QStringLiteral("Windows could not start the uninstaller of CertiFried Studio for your own OBS. "
						    "You can remove it in Windows Settings > Apps > Installed apps."));
		break;
	}
}

void UpdatesDialog::onRetireKeep()
{
	updater_->setElectronRetireAnswer(RetireAnswer::Kept);
	retire_->setVisible(false);
}

void UpdatesDialog::onRollback()
{
	const auto target = updater_->rollbackVersion();
	if (!target) {
		return;
	}

	const QString v = QString::fromStdString(formatVersion(*target));
	const auto answer = QMessageBox::question(
		this, QStringLiteral("Roll back"),
		QStringLiteral("Roll back to %1 %2?")
			.arg(v, QString::fromStdString(whenItQuits(closeHidesToTrayNow(), "CertiFried Studio"))));
	if (answer != QMessageBox::Yes) {
		return;
	}

	updater_->requestRollback();
	refreshRollback();
}

} // namespace cf
