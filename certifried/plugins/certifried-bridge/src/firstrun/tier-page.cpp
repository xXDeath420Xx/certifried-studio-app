// Page 3, "Best settings for this PC" (Task 4.1): the performance guard's recommend() (Task 3.1) for the PC facts it
// probed when OBS finished loading, through its proc performance_guard_recommend(out string json). Apply or Skip, Skip
// chosen until the person picks Apply: an imported profile is never overwritten without this explicit choice. The
// change itself is written when the app closes, to the profile it opens next (import-files.hpp applyPlanAtClose).
// Without the guard (another build, or it did not load) the page says so and nothing is applied.
//
// Controller ruling (Task 4.4a, tierVideo): a profile from OBS Studio keeps its canvas, and Apply sets only the output
// (fitted into that canvas), the frame rate, the encoder and the bitrate. When that canvas is larger than the tier's, a
// separate checkbox (off by default, only with Apply) also shrinks it; the scenes are then rescaled.

#include "firstrun/pages.hpp"

#include <obs-module.h>

#include <QButtonGroup>
#include <QCheckBox>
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

std::string recommendationText(const TierRecommendation &r, const TierVideo &video,
			       const std::optional<VideoSize> &current)
{
	const auto size = [](const VideoSize &v) { return std::to_string(v.w) + "x" + std::to_string(v.h); };
	std::string text = "Stream encoder: " + std::string(encoderName(r.encoder)) + ".\n";
	if (video.setCanvas) {
		text += "Canvas " + size(video.canvas) + ", output " + size(video.output);
	} else if (video.setOutput) {
		text += "Canvas " + (current ? size(*current) : std::string("unchanged")) +
			" (kept from your profile, so your scenes keep their layout), output " + size(video.output);
	} else {
		text += "Canvas and output unchanged (OBS sets them for your profile)";
	}
	text += ", " + std::to_string(r.fps) + " frames a second, " + std::to_string(r.bitrateKbps) + " kbps";
	if (video.setOutput) {
		text += ", downscale filter " + std::string(r.filter == "lanczos" ? "Lanczos" : "Bicubic");
	}
	return text + ".";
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
	shrink_ = new QCheckBox(this);
	shrink_->hide();
	layout->addWidget(shrink_);
	layout->addStretch(1);
	// Qt slots: nothing may escape them.
	auto refreshSafely = [this]() {
		try {
			refresh();
		} catch (...) {
			blog(LOG_WARNING, "[certifried-bridge] first run: the tier page could not update its text");
		}
	};
	connect(apply_, &QRadioButton::toggled, this, refreshSafely);
	connect(shrink_, &QCheckBox::toggled, this, refreshSafely);
}

void TierPage::initializePage()
{
	WizardState &s = *state_;
	std::string why;
	s.recommendation = guardRecommendation(&why);
	offerShrink_ = false;
	shrink_->setChecked(false); // off by default, every time the page opens
	shrink_->hide();
	if (!s.recommendation) {
		text_->setText(QString::fromStdString(why));
		apply_->setEnabled(false);
		skip_->setChecked(true);
		return;
	}
	const TierRecommendation &r = *s.recommendation;
	offerShrink_ = offerShrinkCanvas(r, s.importedProfile, s.profileCanvas);
	if (offerShrink_) {
		shrink_->setText(QStringLiteral("Also shrink the canvas to %1x%2. Your scenes will be rescaled.")
					 .arg(r.canvasW)
					 .arg(r.canvasH));
		shrink_->show();
	}
	apply_->setEnabled(true);
	if (s.acceptAll) {
		apply_->setChecked(true); // CI's accept-all run: the explicit Apply (the canvas checkbox stays off)
	}
	refresh();
}

void TierPage::refresh()
{
	const WizardState &s = *state_;
	shrink_->setEnabled(offerShrink_ && apply_->isChecked());
	if (!s.recommendation) {
		return;
	}
	const TierRecommendation &r = *s.recommendation;
	const bool shrink = offerShrink_ && shrink_->isChecked();
	const TierVideo video = tierVideo(r, s.importedProfile, s.profileCanvas, shrink);
	std::string text = "This PC is in quality tier " + std::to_string(r.tier) + " of 4.\n\n" +
			   recommendationText(r, video, s.profileCanvas);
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
}

bool TierPage::validatePage()
{
	state_->applyTier = state_->recommendation.has_value() && apply_->isChecked();
	state_->shrinkCanvas = state_->applyTier && offerShrink_ && shrink_->isChecked();
	return true;
}

int TierPage::nextId() const
{
	return state_->offerHybrid ? kPageRecording : -1;
}

} // namespace cf::firstrun
