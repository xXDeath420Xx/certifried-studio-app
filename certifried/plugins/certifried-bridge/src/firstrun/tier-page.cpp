// Page 3, "Best settings for this PC" (Task 4.1): the performance guard's recommend() (Task 3.1) for the PC facts it
// probed when OBS finished loading, through its proc performance_guard_recommend(out string json). Apply or Skip, Skip
// chosen until the person picks Apply: an imported profile is never overwritten without this explicit choice. The
// change itself is written when the app closes, to the profile it opens next (import-files.hpp applyPlanAtClose).
// Without the guard (another build, or it did not load) the page says so and nothing is applied.

#include "firstrun/pages.hpp"

#include <obs-module.h>

#include <QButtonGroup>
#include <QLabel>
#include <QRadioButton>
#include <QVBoxLayout>

namespace cf::firstrun {

namespace {

const char *encoderName(const std::string &id)
{
	if (id == "nvenc_h264") {
		return "the NVIDIA graphics card's H.264 encoder (NVENC)";
	}
	if (id == "amf_h264") {
		return "the AMD graphics card's H.264 encoder";
	}
	if (id == "qsv_h264") {
		return "Intel Quick Sync H.264";
	}
	if (id == "x264") {
		return "x264 (the processor)";
	}
	return "the recommended encoder";
}

} // namespace

std::optional<TierRecommendation> guardRecommendation(std::string *why)
{
	proc_handler_t *ph = obs_get_proc_handler();
	calldata_t cd;
	calldata_init(&cd);
	std::string json;
	const bool found = ph && proc_handler_call(ph, "performance_guard_recommend", &cd);
	if (found) {
		const char *s = calldata_string(&cd, "json");
		json = s ? s : "";
	}
	calldata_free(&cd);
	if (!found) {
		if (why) {
			*why = "The performance guard is not running in this app, so there is no recommendation. The current "
			       "settings stay as they are.";
		}
		return std::nullopt;
	}
	auto r = parseRecommendation(json);
	if (!r && why) {
		*why = "The PC check has not finished, so there is no recommendation yet. The Performance dock shows one "
		       "later.";
	}
	return r;
}

std::string recommendationText(const TierRecommendation &r)
{
	return "Stream encoder: " + std::string(encoderName(r.encoder)) + ".\nCanvas " + std::to_string(r.canvasW) + "x" +
	       std::to_string(r.canvasH) + ", output " + std::to_string(r.outputW) + "x" + std::to_string(r.outputH) +
	       ", " + std::to_string(r.fps) + " frames a second, " + std::to_string(r.bitrateKbps) +
	       " kbps, downscale filter " + (r.filter == "lanczos" ? "Lanczos" : "Bicubic") + ".";
}

TierPage::TierPage(std::shared_ptr<WizardState> state, QWidget *parent) : QWizardPage(parent), state_(std::move(state))
{
	setTitle(QStringLiteral("Best settings for this PC"));
	auto *layout = new QVBoxLayout(this);
	text_ = new QLabel(this);
	text_->setWordWrap(true);
	text_->setTextInteractionFlags(Qt::TextSelectableByMouse);
	layout->addWidget(text_);
	apply_ = new QRadioButton(QStringLiteral("Apply these settings"), this);
	skip_ = new QRadioButton(QStringLiteral("Skip (keep the current settings)"), this);
	auto *group = new QButtonGroup(this);
	group->addButton(apply_);
	group->addButton(skip_);
	skip_->setChecked(true);
	layout->addWidget(apply_);
	layout->addWidget(skip_);
	layout->addStretch(1);
}

void TierPage::initializePage()
{
	WizardState &s = *state_;
	std::string why;
	s.recommendation = guardRecommendation(&why);
	if (!s.recommendation) {
		text_->setText(QString::fromStdString(why));
		apply_->setEnabled(false);
		skip_->setChecked(true);
		return;
	}
	const TierRecommendation &r = *s.recommendation;
	std::string text = "This PC is in quality tier " + std::to_string(r.tier) + " of 4.\n\n" + recommendationText(r);
	if (!r.reasons.empty()) {
		text += "\n\nWhy:";
		for (const std::string &reason : r.reasons) {
			text += "\n- " + reason;
		}
	}
	text += s.copySettings ? "\n\nApply changes the profile you copied from OBS Studio, when CertiFried Studio "
				 "restarts at the end of this wizard."
			       : "\n\nApply changes this app's profile when CertiFried Studio restarts at the end of this "
				 "wizard.";
	text_->setText(QString::fromStdString(text));
	apply_->setEnabled(true);
	if (s.acceptAll) {
		apply_->setChecked(true); // CI's accept-all run: the explicit Apply
	}
}

bool TierPage::validatePage()
{
	state_->applyTier = state_->recommendation.has_value() && apply_->isChecked();
	return true;
}

int TierPage::nextId() const
{
	return state_->offerHybrid ? kPageRecording : -1;
}

} // namespace cf::firstrun
