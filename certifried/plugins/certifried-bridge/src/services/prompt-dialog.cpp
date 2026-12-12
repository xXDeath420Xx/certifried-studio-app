#include "services/prompt-dialog.hpp"

#include <obs-frontend-api.h>

#include <QDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QList>
#include <QMainWindow>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>

namespace cf {

namespace {

constexpr std::size_t kMaxOpenPrompts = 4;

// Studio's --cf-* tokens (desktop/studio/src/renderer/styles.css), per theme.
struct Theme {
	const char *bg, *surface2, *surface3, *inset, *borderStrong, *text, *text2, *text3, *accent, *accentHover,
		*onAccent, *accentLine;
};
constexpr Theme kDark{"#0e0f11", "#1b1d21", "#23262b", "#0b0c0e", "#3a3d44", "#ececef",
		      "#a7a9b1", "#8a8c95", "#b4e04f", "#c5ea6e", "#0f1409", "rgba(180, 224, 79, 115)"};
constexpr Theme kLight{"#f6f7f8", "#f3f4f6", "#e9ebee", "#ffffff", "#c3c7ce", "#16181c",
		       "#4a4f58", "#5f646e", "#4a7a10", "#3d6609", "#ffffff", "rgba(74, 122, 16, 115)"};
constexpr Theme kSand{"#faf6ef", "#f2ece1", "#e9e1d3", "#fffdf9", "#cbbfa9", "#241d14",
		      "#4a4f58", "#5f646e", "#4a7a10", "#3d6609", "#ffffff", "rgba(74, 122, 16, 115)"};

QString promptStyleSheet(const std::string &theme)
{
	const Theme &t = theme == "light" ? kLight : theme == "sand" ? kSand : kDark;
	std::string css =
		"QDialog#cfPrompt { background: {bg}; }"
		"QDialog#cfPrompt QLabel { color: {text}; font-family: 'Segoe UI'; font-size: 14px; }"
		"QDialog#cfPrompt QLabel#cfFrom { color: {text3}; font-size: 12px; }"
		"QDialog#cfPrompt QLabel#cfMessage { font-size: 15px; }"
		"QDialog#cfPrompt QLabel#cfLeft { color: {text2}; font-size: 13px; }"
		"QDialog#cfPrompt QScrollArea, QDialog#cfPrompt QScrollArea > QWidget > QWidget"
		" { background: transparent; border: none; }"
		"QDialog#cfPrompt QPushButton { font-family: 'Segoe UI'; font-size: 13px; font-weight: 500;"
		" padding: 6px 12px; border-radius: 6px; border: 1px solid {borderStrong}; background: {surface2};"
		" color: {text}; }"
		"QDialog#cfPrompt QPushButton:hover { background: {surface3}; }"
		"QDialog#cfPrompt QPushButton:focus { border: 2px solid {accentLine}; padding: 5px 11px; }"
		"QDialog#cfPrompt QPushButton[cfPrimary=\"true\"] { background: {accent}; border-color: {accent};"
		" color: {onAccent}; }"
		"QDialog#cfPrompt QPushButton[cfPrimary=\"true\"]:hover { background: {accentHover}; }"
		"QDialog#cfPrompt QPushButton[cfPrimary=\"true\"]:focus { border: 2px solid {accentLine}; }"
		"QDialog#cfPrompt QLineEdit { font-family: 'Segoe UI'; font-size: 14px; padding: 7px 10px;"
		" border-radius: 6px; border: 1px solid {borderStrong}; background: {inset}; color: {text}; }"
		"QDialog#cfPrompt QLineEdit:focus { border: 2px solid {accentLine}; padding: 6px 9px; }";
	const std::pair<const char *, const char *> tokens[] = {
		{"{bg}", t.bg},
		{"{surface2}", t.surface2},
		{"{surface3}", t.surface3},
		{"{inset}", t.inset},
		{"{borderStrong}", t.borderStrong},
		{"{text}", t.text},
		{"{text2}", t.text2},
		{"{text3}", t.text3},
		{"{accentHover}", t.accentHover},
		{"{accentLine}", t.accentLine},
		{"{onAccent}", t.onAccent},
		{"{accent}", t.accent},
	};
	for (const auto &[token, value] : tokens) {
		for (std::size_t at = css.find(token); at != std::string::npos; at = css.find(token, at)) {
			css.replace(at, std::strlen(token), value);
			at += std::strlen(value);
		}
	}
	return QString::fromStdString(css);
}

// The choices' row: wraps like prompt.css's flex-wrap.
class FlowLayout : public QLayout {
public:
	FlowLayout(QWidget *parent, int spacing) : QLayout(parent), spacing_(spacing)
	{
		setContentsMargins(0, 0, 0, 0);
	}
	~FlowLayout() override
	{
		while (QLayoutItem *item = takeAt(0)) {
			delete item;
		}
	}
	void addItem(QLayoutItem *item) override { items_.append(item); }
	int count() const override { return static_cast<int>(items_.size()); }
	QLayoutItem *itemAt(int i) const override { return i >= 0 && i < items_.size() ? items_.at(i) : nullptr; }
	QLayoutItem *takeAt(int i) override { return i >= 0 && i < items_.size() ? items_.takeAt(i) : nullptr; }
	Qt::Orientations expandingDirections() const override { return {}; }
	bool hasHeightForWidth() const override { return true; }
	int heightForWidth(int width) const override { return arrange(QRect(0, 0, width, 0), false); }
	void setGeometry(const QRect &rect) override
	{
		QLayout::setGeometry(rect);
		arrange(rect, true);
	}
	QSize sizeHint() const override { return minimumSize(); }
	QSize minimumSize() const override
	{
		QSize s;
		for (QLayoutItem *item : items_) {
			s = s.expandedTo(item->minimumSize());
		}
		return s;
	}

private:
	int arrange(const QRect &rect, bool apply) const
	{
		int x = rect.x(), y = rect.y(), line = 0;
		for (QLayoutItem *item : items_) {
			const QSize hint =
				item->sizeHint().boundedTo(QSize(rect.width() > 0 ? rect.width() : 4096, 4096));
			if (x > rect.x() && x + hint.width() > rect.right() + 1) {
				x = rect.x();
				y += line + spacing_;
				line = 0;
			}
			if (apply) {
				item->setGeometry(QRect(QPoint(x, y), hint));
			}
			x += hint.width() + spacing_;
			line = std::max(line, hint.height());
		}
		return y + line - rect.y();
	}

	QList<QLayoutItem *> items_;
	int spacing_;
};

class PromptDialog : public QDialog {
public:
	PromptDialog(const PromptRequest &q, Reply reply) : QDialog(nullptr), reply_(std::move(reply))
	{
		setObjectName(QStringLiteral("cfPrompt"));
		setAttribute(Qt::WA_DeleteOnClose);
		setWindowFlags(Qt::Dialog | Qt::WindowTitleHint | Qt::WindowCloseButtonHint | Qt::WindowStaysOnTopHint |
			       Qt::MSWindowsFixedSizeDialogHint);
		setWindowModality(Qt::NonModal);
		setWindowTitle(QString::fromStdString(q.title));
		setFixedSize(460, q.kind == "text" ? 300 : 260);
		setStyleSheet(promptStyleSheet(q.theme));

		auto *main = new QVBoxLayout(this);
		main->setContentsMargins(20, 18, 20, 18);
		main->setSpacing(12);

		auto *from = new QLabel(QStringLiteral("An automation is asking"), this);
		from->setObjectName(QStringLiteral("cfFrom"));
		from->setTextFormat(Qt::PlainText);
		main->addWidget(from);

		// The message: plain text only (never rich text from an automation), newlines kept, scrolls past 110 px.
		auto *message = new QLabel(QString::fromStdString(q.message));
		message->setObjectName(QStringLiteral("cfMessage"));
		message->setTextFormat(Qt::PlainText);
		message->setWordWrap(true);
		message->setAlignment(Qt::AlignLeft | Qt::AlignTop);
		auto *scroll = new QScrollArea(this);
		scroll->setWidget(message);
		scroll->setWidgetResizable(true);
		scroll->setFrameShape(QFrame::NoFrame);
		scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		scroll->setMaximumHeight(110);
		scroll->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
		main->addWidget(scroll);

		auto *buttons = new QHBoxLayout();
		buttons->setSpacing(6);
		QWidget *firstFocus = nullptr;

		if (q.kind == "yesno") {
			buttons->addWidget(button(QStringLiteral("No"), "no", false));
			QPushButton *yes = button(QStringLiteral("Yes"), "yes", true);
			buttons->addWidget(yes);
			firstFocus = yes;
		} else if (q.kind == "choice") {
			auto *choices = new QWidget(this);
			auto *flow = new FlowLayout(choices, 6);
			// Shown with spaces for tabs and newlines; answered with the choice as Studio sent it.
			for (std::size_t i = 0; i < q.choices.size() && i < q.choiceLabels.size(); ++i) {
				QPushButton *b = button(QString::fromStdString(q.choiceLabels[i]), q.choices[i], false);
				b->setMaximumWidth(420);
				flow->addWidget(b);
				if (!firstFocus) {
					firstFocus = b;
				}
			}
			main->addWidget(choices);
			buttons->addWidget(skipButton());
		} else {
			text_ = new QLineEdit(this);
			text_->setMaxLength(200);
			text_->setAttribute(Qt::WA_MacShowFocusRect, false);
			main->addWidget(text_);
			buttons->addWidget(skipButton());
			auto *send = new QPushButton(QStringLiteral("Send"), this);
			send->setProperty("cfPrimary", true);
			send->setDefault(true); // Enter in the text box sends, as the form's submit
			connect(send, &QPushButton::clicked, this, [this] {
				const std::string value = text_->text().toStdString();
				finish(&value);
			});
			buttons->addWidget(send);
			firstFocus = text_;
		}

		auto *foot = new QHBoxLayout();
		foot->setSpacing(8);
		left_ = new QLabel(this);
		left_->setObjectName(QStringLiteral("cfLeft"));
		foot->addWidget(left_);
		foot->addStretch(1);
		foot->addLayout(buttons);
		main->addSpacing(4); // prompt.css .prompt-foot margin-top
		main->addLayout(foot);
		main->addStretch(1);

		end_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(q.timeoutMs);
		auto *tick = new QTimer(this);
		connect(tick, &QTimer::timeout, this, [this, tick] {
			if (secondsLeft() <= 0) {
				tick->stop();
			}
			showLeft();
		});
		tick->start(500);
		showLeft();
		// main.js takes the question down at its timeout (prompt.close); this is the fallback if that never comes.
		QTimer::singleShot(q.timeoutMs + 1000, this, [this] { finish(nullptr); });
		firstFocus_ = firstFocus;
	}

	~PromptDialog() override { answer(nullptr); } // closed or deleted without an answer: null

	void present()
	{
		placeOverMainWindow();
		show();
		raise();
		activateWindow();
		if (firstFocus_) {
			firstFocus_->setFocus(Qt::OtherFocusReason);
		}
	}

	// Answers (once) and takes the window down: done() hides it, and deletes it with WA_DeleteOnClose.
	void finish(const std::string *value)
	{
		answer(value);
		done(value ? QDialog::Accepted : QDialog::Rejected);
	}

protected:
	// Esc, and the window's close button (QDialog::closeEvent calls reject()): null.
	void reject() override
	{
		answer(nullptr);
		QDialog::reject();
	}

private:
	QPushButton *button(const QString &text, const std::string &value, bool primary)
	{
		auto *b = new QPushButton(text, this);
		if (primary) {
			b->setProperty("cfPrimary", true);
		}
		connect(b, &QPushButton::clicked, this, [this, value] { finish(&value); });
		return b;
	}

	QPushButton *skipButton()
	{
		auto *b = new QPushButton(QStringLiteral("Skip"), this);
		connect(b, &QPushButton::clicked, this, [this] { finish(nullptr); });
		return b;
	}

	long long secondsLeft() const
	{
		const auto left =
			std::chrono::duration_cast<std::chrono::milliseconds>(end_ - std::chrono::steady_clock::now())
				.count();
		return std::max<long long>(0, std::llround(static_cast<double>(left) / 1000.0));
	}

	void showLeft() { left_->setText(QStringLiteral("%1 s left").arg(secondsLeft())); }

	void answer(const std::string *value)
	{
		if (answered_) {
			return;
		}
		answered_ = true;
		reply_.ok(promptAnswer(value));
	}

	// Centred over OBS's main window when it is on screen, else on the primary screen.
	void placeOverMainWindow()
	{
		auto *mainWindow = static_cast<QMainWindow *>(obs_frontend_get_main_window());
		QRect area;
		if (mainWindow && mainWindow->isVisible() && !mainWindow->isMinimized()) {
			area = mainWindow->frameGeometry();
		} else if (QScreen *screen = QGuiApplication::primaryScreen()) {
			area = screen->availableGeometry();
		}
		if (area.isValid()) {
			move(area.center() - QPoint(width() / 2, height() / 2));
		}
	}

	Reply reply_;
	bool answered_ = false;
	QLineEdit *text_ = nullptr;
	QLabel *left_ = nullptr;
	QWidget *firstFocus_ = nullptr;
	std::chrono::steady_clock::time_point end_;
};

} // namespace

Prompts::~Prompts()
{
	closeAll();
}

bool Prompts::show(const PromptRequest &request, Reply reply)
{
	close(request.promptId); // the same id again replaces it
	for (auto it = open_.begin(); it != open_.end();) {
		it = it->second.isNull() ? open_.erase(it) : std::next(it); // answered and gone
	}
	if (openCount() >= kMaxOpenPrompts) {
		return false;
	}
	auto *dialog = new PromptDialog(request, std::move(reply));
	open_[request.promptId] = dialog;
	dialog->present();
	return true;
}

void Prompts::close(const std::string &promptId)
{
	const auto it = open_.find(promptId);
	if (it == open_.end()) {
		return;
	}
	QPointer<QDialog> dialog = it->second;
	open_.erase(it);
	if (dialog) {
		static_cast<PromptDialog *>(dialog.data())->finish(nullptr);
	}
}

void Prompts::closeAll()
{
	std::map<std::string, QPointer<QDialog>> all;
	all.swap(open_);
	for (auto &entry : all) {
		if (entry.second) {
			// Deleted at once (not deleteLater): this also runs at OBS_FRONTEND_EVENT_EXIT.
			auto *dialog = static_cast<PromptDialog *>(entry.second.data());
			dialog->setAttribute(Qt::WA_DeleteOnClose, false);
			dialog->finish(nullptr);
			delete dialog;
		}
	}
}

std::size_t Prompts::openCount() const
{
	return static_cast<std::size_t>(
		std::count_if(open_.begin(), open_.end(), [](const auto &entry) { return !entry.second.isNull(); }));
}

void addPromptMethods(HostMethods &methods, Prompts &prompts)
{
	Prompts *p = &prompts;
	methods.add("prompt.show", [p](const nlohmann::json &params, Reply reply) {
		PromptRequest request;
		const std::string why = parsePromptShow(params, request);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		if (!p->show(request, reply)) {
			reply.fail("busy", "too many questions are open");
		}
	});
	// main.js closed its question window before an answer (its own timer). An unknown id is fine: already answered.
	methods.add("prompt.close", [p](const nlohmann::json &params, Reply reply) {
		std::string promptId;
		const std::string why = parsePromptClose(params, promptId);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		p->close(promptId);
		reply.ok(nlohmann::json::object());
	});
}

} // namespace cf
