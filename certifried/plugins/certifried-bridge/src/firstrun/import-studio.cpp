// Page 2, "Bring over CertiFried Studio" (Task 4.1): Task 2.4's import of the earlier Electron CertiFried Studio runs in
// studio-engine before Studio's own code loads (it has to: Studio reads its settings once at start), so this page asks the
// engine what that import brought over: engine method import.electron, answered with the import's result and marker
// (state, reason, imported, skipped, failed, notices). An engine without the method answers unknown_method: the page
// then says "Studio import needs a newer engine" and the step is skipped. The reply is untrusted (parseStudioImport).

#include "firstrun/pages.hpp"

#include <obs-module.h>

#include <QApplication>
#include <QLabel>
#include <QMetaObject>
#include <QTimer>
#include <QVBoxLayout>

#include <chrono>

namespace cf::firstrun {

namespace {

constexpr int kRetryMs = 1000;
constexpr int kDeadlineMs = 60 * 1000;           // the engine starts or restarts meanwhile
constexpr int kDeadlineAcceptAllMs = 180 * 1000; // CI: a slow first start (the import copies files first)

std::string safeCode(const nlohmann::json &value)
{
	std::string code = "failed";
	if (value.is_object()) {
		const auto it = value.find("code");
		if (it != value.end() && it->is_string()) {
			code = it->get<std::string>();
		}
	}
	if (code.size() > 40 || code.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") != std::string::npos) {
		code = "failed";
	}
	return code;
}

} // namespace

StudioPage::StudioPage(std::shared_ptr<WizardState> state, QWidget *parent)
	: QWizardPage(parent),
	  state_(std::move(state)),
	  alive_(std::make_shared<std::atomic<bool>>(true))
{
	setTitle(QStringLiteral("Bring over CertiFried Studio"));
	auto *layout = new QVBoxLayout(this);
	text_ = new QLabel(this);
	text_->setWordWrap(true);
	text_->setTextInteractionFlags(Qt::TextSelectableByMouse);
	layout->addWidget(text_);
	layout->addStretch(1);
	retry_ = new QTimer(this);
	retry_->setSingleShot(true);
	retry_->setInterval(kRetryMs);
	QObject::connect(retry_, &QTimer::timeout, this, [this]() { ask(); });
	deadline_ = new QTimer(this);
	deadline_->setSingleShot(true);
	QObject::connect(deadline_, &QTimer::timeout, this, [this]() {
		if (!state_->studioDone) {
			blog(LOG_WARNING, "[certifried-bridge] first run: Studio did not answer import.electron in time");
			show({"Studio has not answered yet. The Studio dock's Recent activity shows what it brought over."});
		}
	});
}

StudioPage::~StudioPage()
{
	alive_->store(false);
}

void StudioPage::initializePage()
{
	if (asked_) {
		return;
	}
	asked_ = true;
	if (!state_->ctx.engineRequest) {
		show({"This build of CertiFried Studio has no Studio engine, so there is nothing to bring over."});
		return;
	}
	text_->setText(QStringLiteral("Checking what Studio brought over from your earlier CertiFried Studio…"));
	deadline_->start(state_->acceptAll ? kDeadlineAcceptAllMs : kDeadlineMs);
	ask();
}

void StudioPage::ask()
{
	if (state_->studioDone) {
		return;
	}
	auto alive = alive_;
	StudioPage *self = this;
	const bool sent = state_->ctx.engineRequest(
		"import.electron", nlohmann::json::object(), [alive, self](bool ok, const nlohmann::json &value) {
			// The supervisor's thread: over to the UI thread, where the page may already be gone.
			QMetaObject::invokeMethod(
				qApp,
				[alive, self, ok, value]() {
					if (!alive->load()) {
						return;
					}
					try {
						self->answered(ok, value);
					} catch (...) {
						blog(LOG_WARNING, "[certifried-bridge] first run: the Studio answer failed");
					}
				},
				Qt::QueuedConnection);
		});
	if (!sent) {
		retry_->start(); // the engine is not running yet (starting or restarting)
	}
}

void StudioPage::answered(bool ok, const nlohmann::json &value)
{
	if (state_->studioDone) {
		return;
	}
	if (!ok) {
		const std::string code = safeCode(value);
		if (code == "unknown_method") {
			blog(LOG_INFO, "[certifried-bridge] first run: Studio import needs a newer engine; step skipped");
			show({"Studio import needs a newer engine.",
			      "Studio still brings over the settings of your earlier CertiFried Studio by itself when it "
			      "first starts; the Studio dock's Recent activity shows what it brought over."});
			return;
		}
		if (code == "link_closed" || code == "host_stopping") {
			retry_->start(); // the engine restarted; ask the next one
			return;
		}
		blog(LOG_WARNING, "[certifried-bridge] first run: import.electron failed (%s)", code.c_str());
		show({"Studio could not say what it brought over (" + code +
		      "). The Studio dock's Recent activity shows what it did."});
		return;
	}
	const auto parsed = parseStudioImport(value);
	if (!parsed) {
		show({"Studio gave an answer this app does not understand."});
		return;
	}
	blog(LOG_INFO, "[certifried-bridge] first run: Studio import state '%s', %zu item(s) brought over",
	     parsed->state.c_str(), parsed->imported.size());
	show(studioImportLines(*parsed));
}

void StudioPage::show(const std::vector<std::string> &lines)
{
	state_->studioLines = lines;
	state_->studioDone = true;
	retry_->stop();
	deadline_->stop();
	QString text;
	for (const std::string &l : lines) {
		if (!text.isEmpty()) {
			text += QStringLiteral("\n\n");
		}
		text += QString::fromStdString(l);
	}
	text_->setText(text);
}

int StudioPage::nextId() const
{
	return kPageTier;
}

} // namespace cf::firstrun
