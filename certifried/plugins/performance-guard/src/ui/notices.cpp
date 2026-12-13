#include "ui/notices.hpp"

#include <obs-module.h>

#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QWidget>

namespace cf::guard {

namespace {

constexpr int kShowMs = 10000;
constexpr qsizetype kTrayTextMax = 255; // NOTIFYICONDATA szInfo holds 256 characters with its terminator
constexpr const char *kTitle = "CertiFried Studio: performance";
constexpr const char *kHint = " Open the Performance dock for fixes.";

QSystemTrayIcon *visibleTray(QMainWindow *main)
{
	if (!main || !QSystemTrayIcon::supportsMessages()) {
		return nullptr;
	}
	for (QSystemTrayIcon *tray : main->findChildren<QSystemTrayIcon *>()) {
		if (tray->isVisible()) {
			return tray;
		}
	}
	return nullptr;
}

// A note in the main window's bottom-right corner that never activates or takes focus and is not topmost.
void showNote(QMainWindow *main, const QString &text)
{
	if (!main || !main->isVisible() || main->isMinimized()) {
		return;
	}
	auto *note = new QWidget(main, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
	note->setAttribute(Qt::WA_ShowWithoutActivating);
	note->setAttribute(Qt::WA_DeleteOnClose);
	note->setFocusPolicy(Qt::NoFocus);
	note->setObjectName(QStringLiteral("cfGuardNotice"));
	auto *layout = new QHBoxLayout(note);
	auto *label = new QLabel(note);
	label->setTextFormat(Qt::PlainText); // scene and module names are the person's own text, never markup
	label->setText(text);
	label->setWordWrap(true);
	label->setMaximumWidth(360);
	label->setFocusPolicy(Qt::NoFocus);
	layout->addWidget(label);
	note->setStyleSheet(QStringLiteral(
		"#cfGuardNotice { border: 1px solid #d29922; border-radius: 4px; background: palette(window); }"));
	note->adjustSize();
	const QRect g = main->geometry();
	note->move(g.right() - note->width() - 24, g.bottom() - note->height() - 48);
	note->show();
	QTimer::singleShot(kShowMs, note, &QWidget::close);
}

} // namespace

void Notices::post(const std::vector<Finding> &findings, double now)
{
	for (const Finding &f : findings) {
		if (f.severity == Severity::Info) {
			continue;
		}
		if (limiter_.allow(f.id, now)) {
			show(f);
		}
	}
}

void Notices::show(const Finding &f)
{
	blog(LOG_INFO, "[performance-guard] notice %s", f.id.c_str());
	const QString text = QString::fromStdString(f.text) + QString::fromUtf8(kHint);
	if (QSystemTrayIcon *tray = visibleTray(main_)) {
		tray->showMessage(QString::fromUtf8(kTitle), text,
				  f.severity == Severity::Critical ? QSystemTrayIcon::Critical
								   : QSystemTrayIcon::Warning,
				  kShowMs);
		return;
	}
	showNote(main_, text);
}

void Notices::showText(const std::string &text)
{
	if (text.empty()) {
		return;
	}
	const QString message = QString::fromStdString(text);
	QSystemTrayIcon *tray = visibleTray(main_);
	const bool noteFits = main_ && main_->isVisible() && !main_->isMinimized();
	if (tray && (message.size() <= kTrayTextMax || !noteFits)) {
		tray->showMessage(QStringLiteral("CertiFried Studio"), message, QSystemTrayIcon::Warning, kShowMs);
		return;
	}
	showNote(main_, message);
}

} // namespace cf::guard
