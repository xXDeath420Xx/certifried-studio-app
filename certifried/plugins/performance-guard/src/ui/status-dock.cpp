#include "ui/status-dock.hpp"

#include "../elevation.hpp" // the module's own (certifried/shared has one of the same name)
#include "probe-rules.hpp"

#include <obs-module.h>

#include <QDesktopServices>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>
#include <cstring>

namespace cf::guard {

namespace {

QString q(const std::string &s)
{
	return QString::fromStdString(s);
}

QLabel *wrapLabel(const QString &text, QWidget *parent, bool smallText = false)
{
	auto *l = new QLabel(text, parent);
	l->setWordWrap(true);
	l->setTextFormat(Qt::PlainText);
	if (smallText) {
		QFont f = l->font();
		f.setPointSizeF(f.pointSizeF() * 0.9);
		l->setFont(f);
	}
	return l;
}

QLabel *heading(const QString &text, QWidget *parent)
{
	auto *l = new QLabel(text, parent);
	QFont f = l->font();
	f.setBold(true);
	l->setFont(f);
	return l;
}

void clearLayout(QVBoxLayout *layout)
{
	while (QLayoutItem *item = layout->takeAt(0)) {
		if (QWidget *w = item->widget()) {
			w->deleteLater();
		}
		delete item;
	}
}

const char *dotColor(StatusLevel level)
{
	switch (level) {
	case StatusLevel::Green:
		return "#3fb950";
	case StatusLevel::Amber:
		return "#d29922";
	case StatusLevel::Red:
		return "#f85149";
	}
	return "#3fb950";
}

// Only the five pages the probes name (probe-rules.cpp settingsUriFor); anything else is never opened.
bool safeSettingsUri(const WinCheck &c)
{
	const char *expected = settingsUriFor(c.id);
	return expected && *expected && c.settingsUri == expected && c.settingsUri.rfind("ms-settings:", 0) == 0;
}

std::string mb(double v)
{
	if (!std::isfinite(v) || v < 0) {
		return "?";
	}
	return std::to_string(static_cast<long long>(std::llround(v)));
}

} // namespace

StatusDock::StatusDock(FixManager *fixes, QWidget *parent) : QWidget(parent), fixes_(fixes)
{
	setObjectName(QStringLiteral("cfPerformanceDock"));
	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	auto *scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	outer->addWidget(scroll);
	auto *body = new QWidget(scroll);
	scroll->setWidget(body);
	auto *v = new QVBoxLayout(body);

	status_ = new QLabel(body);
	status_->setTextFormat(Qt::RichText);
	status_->setWordWrap(true);
	v->addWidget(status_);
	numbers_ = wrapLabel(QStringLiteral("Starting the performance check..."), body, true);
	v->addWidget(numbers_);

	findings_ = new QVBoxLayout();
	v->addLayout(findings_);

	// Task 3.4: empty unless the GPU priority explanation applies.
	elevation_ = new QVBoxLayout();
	v->addLayout(elevation_);

	v->addWidget(heading(QStringLiteral("Fixes"), body));
	fixesBox_ = new QVBoxLayout();
	v->addLayout(fixesBox_);
	message_ = wrapLabel(QString(), body, true);
	message_->hide();
	v->addWidget(message_);
	auto_ = wrapLabel(QString(), body, true);
	v->addWidget(auto_);

	v->addWidget(heading(QStringLiteral("Windows settings"), body));
	checks_ = new QVBoxLayout();
	v->addLayout(checks_);

	v->addWidget(heading(QStringLiteral("Plugins"), body));
	plugins_ = new QVBoxLayout();
	v->addLayout(plugins_);

	v->addWidget(heading(QStringLiteral("This PC"), body));
	pc_ = wrapLabel(QStringLiteral("Checking this PC..."), body, true);
	v->addWidget(pc_);
	v->addStretch(1);

	setAutoOn(false);
	update(nullptr);
}

void StatusDock::setAutoOn(bool on)
{
	autoOn_ = on;
	auto_->setText(
		on ? QStringLiteral("Auto-fix while live is on: by itself it only lowers the stream bitrate and hides "
				    "the sources you marked optional, and undoes that after 5 minutes without "
				    "problems (Tools > Performance guard).")
		   : QStringLiteral("Auto-fix while live is off (Tools > Performance guard)."));
}

void StatusDock::update(const std::shared_ptr<const MonitorSnapshot> &snap)
{
	try {
		if (snap) {
			snap_ = snap;
		}
		const std::vector<Finding> findings = snap_ ? snap_->findings : std::vector<Finding>{};
		const StatusLevel level = statusLevel(findings);
		const bool sampling = snap_ && snap_->seq > 0;
		status_->setText(QStringLiteral("<span style=\"color:%1\">&#9679;</span> %2")
					 .arg(QString::fromUtf8(dotColor(level)),
					      sampling ? QString::fromUtf8(statusText(findings)).toHtmlEscaped()
						       : QStringLiteral("Starting the performance check...")));

		if (sampling) {
			const StatsSample &s = snap_->stats;
			std::string n;
			if (s.gpuUtil) {
				n += "GPU load " + std::to_string(static_cast<int>(std::lround(*s.gpuUtil))) + "%";
			}
			if (s.gpuTempC) {
				n += std::string(n.empty() ? "" : ", ") +
				     std::to_string(static_cast<int>(std::lround(*s.gpuTempC))) +
				     " \xC2\xB0"
				     "C";
			}
			if (s.vramUsedMB && s.vramBudgetMB && *s.vramBudgetMB > 0) {
				n += std::string(n.empty() ? "" : ". ") +
				     "Video memory used by CertiFried Studio: " + mb(*s.vramUsedMB) + " of the " +
				     mb(*s.vramBudgetMB) + " MB Windows allows it.";
			}
			const Sample &p = snap_->perSecond;
			n += std::string(n.empty() ? "" : " ") + "Last second: " + std::to_string(p.renderLagged) +
			     " frame(s) late to render, " + std::to_string(p.encodeSkipped) + " skipped by the encoder";
			if (s.streaming) {
				n += ", " + std::to_string(p.netDropped) + " dropped on the network";
			}
			n += ".";
			numbers_->setText(q(n));
		}

		if (snap_ && snap_->facts) {
			const PcFacts &f = *snap_->facts;
			std::string t = (f.gpuName.empty() ? std::string("Unknown graphics card") : f.gpuName);
			if (f.vramMB) {
				t += ", " + std::to_string(f.vramMB) + " MB video memory";
			}
			t += ", " + std::to_string(f.cpuCores) + " cores / " + std::to_string(f.cpuThreads) +
			     " threads, " + std::to_string(f.ramMB / 1024) + " GB RAM.";
			if (snap_->recommendation) {
				const Recommendation &r = *snap_->recommendation;
				t += " Quality tier " + std::to_string(r.tier) +
				     " of 4: " + std::to_string(r.outputWidth) + "x" + std::to_string(r.outputHeight) +
				     " at " + std::to_string(r.fps) + " fps, " + std::to_string(r.bitrateKbps) +
				     " kbps, stream encoder " + encoderDisplayName(r.encoder) + ".";
			}
			pc_->setText(q(t));
		}

		rebuildFindings();
		rebuildElevation();
		rebuildFixes();
		rebuildChecks();
		rebuildPlugins();
	} catch (...) {
		blog(LOG_WARNING, "[performance-guard] the Performance dock could not be updated");
	}
}

void StatusDock::setExtras(const DockExtras &extras)
{
	extras_ = extras;
	update(nullptr);
}

void StatusDock::rebuildElevation()
{
	const bool candidate = offerElevation(extras_.priority, extras_.renderLagSeen, extras_.elevated);
	// Asked only while the section may show (the frontend proc and the bridge's proc, both UI thread).
	const bool busy = candidate && extras_.splitTokenAdmin && outputsBusyForReset();
	const bool queued = candidate && extras_.splitTokenAdmin && extras_.installQueued && extras_.installQueued();
	const ElevationOffer o = elevationOffer(extras_.priority, extras_.renderLagSeen, extras_.elevated,
						extras_.splitTokenAdmin, busy, queued, extras_.restartPending);
	const std::string sig = std::string(o.show ? "1" : "0") + (o.button ? "1" : "0") + (o.enabled ? "1" : "0") +
				o.note + "|" + extras_.elevationMessage;
	if (sig == elevationSig_) {
		return;
	}
	elevationSig_ = sig;
	clearLayout(elevation_);
	if (!o.show) {
		return;
	}
	auto *parent = status_->parentWidget();
	auto *row = new QFrame(parent);
	row->setFrameShape(QFrame::StyledPanel);
	auto *rv = new QVBoxLayout(row);
	rv->addWidget(heading(QStringLiteral("Graphics priority"), row));
	rv->addWidget(wrapLabel(QString::fromUtf8(elevationExplanation()), row, true));
	if (!o.note.empty()) {
		rv->addWidget(wrapLabel(q(o.note), row, true));
	}
	if (!extras_.elevationMessage.empty()) {
		rv->addWidget(wrapLabel(q(extras_.elevationMessage), row, true));
	}
	if (o.button) {
		auto *button = new QPushButton(QStringLiteral("Restart elevated"), row);
		button->setEnabled(o.enabled && extras_.restartElevated);
		QObject::connect(button, &QPushButton::clicked, this, [this]() {
			try {
				// The plugin checks again at the click (busy, queued install, pending).
				if (extras_.restartElevated) {
					extras_.restartElevated();
				}
			} catch (...) {
				blog(LOG_WARNING, "[performance-guard] Restart elevated failed");
			}
		});
		rv->addWidget(button, 0, Qt::AlignLeft);
	}
	elevation_->addWidget(row);
}

void StatusDock::rebuildPlugins()
{
	std::string sig = std::to_string(extras_.thirdPartyPlugins) + "|";
	for (const std::string &s : extras_.crashFlagged) {
		sig += s + "\n";
	}
	if (sig == pluginsSig_ && !plugins_->isEmpty()) {
		return;
	}
	pluginsSig_ = sig;
	clearLayout(plugins_);
	auto *parent = status_->parentWidget();
	const QString count =
		extras_.thirdPartyPlugins == 0
			? QStringLiteral("No third-party plugins are loaded.")
			: QStringLiteral("%1 third-party plugin(s) loaded (not part of CertiFried Studio).")
				  .arg(static_cast<qulonglong>(extras_.thirdPartyPlugins));
	plugins_->addWidget(wrapLabel(count, parent, true));
	for (const std::string &name : extras_.crashFlagged) {
		plugins_->addWidget(wrapLabel(QString::fromUtf8("\xE2\x9A\xA0 ") + q(name) +
						      QStringLiteral(" was named in a recent crash report."),
					      parent, true));
	}
	if (extras_.thirdPartyPlugins > 0 && extras_.showPlugins) {
		auto *button = new QPushButton(QStringLiteral("Show plugins"), parent);
		QObject::connect(button, &QPushButton::clicked, this, [this]() {
			try {
				if (extras_.showPlugins) {
					extras_.showPlugins();
				}
			} catch (...) {
				blog(LOG_WARNING, "[performance-guard] the plugins view could not be opened");
			}
		});
		plugins_->addWidget(button, 0, Qt::AlignLeft);
	}
}

void StatusDock::rebuildFindings()
{
	const std::vector<Finding> findings = snap_ ? snap_->findings : std::vector<Finding>{};
	std::string sig;
	for (const Finding &f : findings) {
		sig += f.id + "|" + f.text + "\n";
	}
	if (sig == findingsSig_ && !findings_->isEmpty()) {
		return;
	}
	findingsSig_ = sig;
	clearLayout(findings_);
	auto *parent = status_->parentWidget();
	for (const Finding &f : findings) {
		const char *mark = f.severity == Severity::Critical  ? "\xE2\x9B\x94 "  // no entry
				   : f.severity == Severity::Warning ? "\xE2\x9A\xA0 "  // warning
								     : "\xE2\x84\xB9 "; // info
		findings_->addWidget(wrapLabel(QString::fromUtf8(mark) + q(f.text), parent));
	}
	if (findings.empty()) {
		findings_->addWidget(wrapLabel(QString(), parent, true));
	}
}

void StatusDock::rebuildFixes()
{
	const std::vector<FixView> views = fixes_->views();
	std::string sig;
	for (const FixView &v : views) {
		sig += std::string(fixId(v.fix)) + buttonState(v) + v.detail + (v.byAuto ? "a" : "") + "\n";
	}
	if (sig == fixesSig_ && !fixesBox_->isEmpty()) {
		return;
	}
	fixesSig_ = sig;
	clearLayout(fixesBox_);
	auto *parent = status_->parentWidget();
	int shown = 0;
	for (const FixView &v : views) {
		const std::string state = buttonState(v);
		if (state == "hidden") {
			continue;
		}
		++shown;
		auto *row = new QFrame(parent);
		row->setFrameShape(QFrame::StyledPanel);
		auto *rv = new QVBoxLayout(row);
		rv->addWidget(heading(QString::fromUtf8(fixTitle(v.fix)), row));
		rv->addWidget(wrapLabel(QString::fromUtf8(fixExplanation(v.fix)), row, true));
		std::string detail = v.detail;
		if (state == "waiting") {
			detail = std::string(kAvailableAfterStop) + (detail.empty() ? "" : " " + detail);
		}
		if (!detail.empty()) {
			rv->addWidget(wrapLabel(q(detail), row, true));
		}
		const bool undo = v.applied;
		auto *button = new QPushButton(undo ? QStringLiteral("Undo") : QStringLiteral("Apply"), row);
		button->setEnabled(state == "apply" || state == "undo");
		const FixId fix = v.fix;
		QObject::connect(button, &QPushButton::clicked, this, [this, fix, undo]() { onFixButton(fix, undo); });
		rv->addWidget(button, 0, Qt::AlignLeft);
		fixesBox_->addWidget(row);
	}
	if (shown == 0) {
		fixesBox_->addWidget(wrapLabel(QStringLiteral("Nothing to fix right now."), parent, true));
	}
}

void StatusDock::rebuildChecks()
{
	const std::vector<WinCheck> checks = snap_ ? snap_->checks : std::vector<WinCheck>{};
	std::string sig;
	for (const WinCheck &c : checks) {
		sig += c.id + (c.ok ? "1" : "0") + c.text + c.settingsUri + "\n";
	}
	if (sig == checksSig_ && !checks_->isEmpty()) {
		return;
	}
	checksSig_ = sig;
	clearLayout(checks_);
	auto *parent = status_->parentWidget();
	if (checks.empty()) {
		checks_->addWidget(wrapLabel(QStringLiteral("Checking..."), parent, true));
		return;
	}
	for (const WinCheck &c : checks) {
		auto *row = new QWidget(parent);
		auto *rv = new QVBoxLayout(row);
		rv->setContentsMargins(0, 2, 0, 2);
		rv->addWidget(
			wrapLabel(QString::fromUtf8(c.ok ? "\xE2\x9C\x94 " : "\xE2\x9A\xA0 ") + q(c.text), row, true));
		if (safeSettingsUri(c)) {
			auto *open = new QPushButton(QStringLiteral("Open Windows settings"), row);
			const QString uri = q(c.settingsUri);
			QObject::connect(open, &QPushButton::clicked, row, [uri]() {
				// Opens the Settings page only; the guard never changes a Windows setting.
				QDesktopServices::openUrl(QUrl(uri));
			});
			rv->addWidget(open, 0, Qt::AlignLeft);
		}
		checks_->addWidget(row);
	}
}

void StatusDock::onFixButton(FixId fix, bool undo)
{
	try {
		std::string message;
		if (undo) {
			fixes_->revert(fix, message);
		} else {
			fixes_->apply(fix, message);
		}
		message_->setText(q(message));
		message_->setVisible(!message.empty());
		fixesSig_.clear();
		update(nullptr);
	} catch (...) {
		blog(LOG_WARNING, "[performance-guard] a fix button failed");
	}
}

} // namespace cf::guard
