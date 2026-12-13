// Page 4, "Recordings" (Task 4.1, spec 10.3): only when the profile the app opens next (the one copied from OBS Studio,
// or its own after Setup's copy) records to plain MP4. A plain
// MP4 is unreadable after a crash, a black screen or a forced restart; hybrid MP4 (OBS 33's own default for new
// profiles) survives them. Offered, never switched silently: the change is written when the app closes, to the copied
// profile, and only if it still records to plain MP4 then (import-files.hpp applyPlanAtClose).

#include "firstrun/pages.hpp"

#include <QButtonGroup>
#include <QLabel>
#include <QRadioButton>
#include <QVBoxLayout>

namespace cf::firstrun {

RecordingPage::RecordingPage(std::shared_ptr<WizardState> state, QWidget *parent)
	: QWizardPage(parent),
	  state_(std::move(state))
{
	setTitle(QStringLiteral("Recordings"));
	auto *layout = new QVBoxLayout(this);
	auto *text = new QLabel(
		QStringLiteral("Your profile records to plain MP4. If the app crashes, the PC freezes or "
			       "Windows restarts while it records, a plain MP4 file cannot be opened afterwards.\n\n"
			       "Hybrid MP4 files can: they play everywhere MP4 does and survive a crash or a forced "
			       "restart."),
		this);
	text->setWordWrap(true);
	layout->addWidget(text);
	hybrid_ = new QRadioButton(QStringLiteral("Record to hybrid MP4 (recommended)"), this);
	keep_ = new QRadioButton(QStringLiteral("Keep plain MP4"), this);
	auto *group = new QButtonGroup(this);
	group->addButton(hybrid_);
	group->addButton(keep_);
	hybrid_->setChecked(true);
	layout->addWidget(hybrid_);
	layout->addWidget(keep_);
	layout->addStretch(1);
}

void RecordingPage::initializePage()
{
	hybrid_->setEnabled(state_->offerHybrid);
}

bool RecordingPage::validatePage()
{
	state_->hybridMp4 = state_->offerHybrid && hybrid_->isChecked();
	return true;
}

int RecordingPage::nextId() const
{
	return -1;
}

} // namespace cf::firstrun
