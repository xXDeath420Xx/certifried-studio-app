#include "docks/studio-docks.hpp"

#include "docks/browser-settle.hpp"
#include "docks/dock-place.hpp"

#include <browser-panel.hpp>
#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QCryptographicHash>
#include <QDockWidget>
#include <QFile>
#include <QGuiApplication>
#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QSystemTrayIcon>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <set>
#include <system_error>

namespace cf {

namespace {

constexpr int kFallbackMs = 8000; // a page (not Studio's) that never sets a title of its own is shown after this
constexpr int kHiddenHeight = 1;  // the page's widget while the status text shows
constexpr int kStallMs = 4000;    // a shown page that has not started loading by then gets its browser made again
constexpr int kMaxRemakes = 5;
constexpr int kStartScriptMs = 250;
constexpr int kStartScriptRuns = 60; // 15 s of shown runs
constexpr int kReconnectWaitMs = 20000;
// Task 4.4a: how long the close waits for CEF's thread to run the queued tasks that make the docks' browsers, and how
// long a replaced browser widget waits before it is deleted.
constexpr std::chrono::milliseconds kCloseSettle{5000};
constexpr std::chrono::milliseconds kRetireSettle{10000};
constexpr const char *kSmokeDockId = "certifried-smoke-slow";
constexpr const char *kSmokeTabDockId = "certifried-smoke-tab";
// The docks' old on-disk stores (betas up to 33.0.3-cf.57); the stores are now in memory only (Docks::cookies).
constexpr const char *kStudioCookies = "certifried_studio_dock";
constexpr const char *kServerCookies = "certifried_server_docks";

const QString kOpening = QStringLiteral("Opening…");
const QString kStudioOpening = QStringLiteral("Opening Studio…");
const QString kStudioWaiting = QStringLiteral("Studio is starting…");
const QString kNoBrowser = QStringLiteral("This dock needs the app's browser module, which did not load.");
const QString kStudioNoStore =
	QStringLiteral("Studio couldn't open its private browser storage. It tries again when Studio restarts.");
const QString kServerNoStore = QStringLiteral("This dock couldn't open its private browser storage.");
const QString kServerWaiting =
	QStringLiteral("Waiting for Studio. Studio fills this dock once it is connected to CertiFried.");
const QString kDidNotLoad = QStringLiteral("This page did not load. Trying again…");
const QString kNotSetUp = QStringLiteral("CertiFried docks are not set up yet.");
const QString kDenied = QStringLiteral("This dock's key was replaced or removed.");
const QString kAsking = QStringLiteral("Asking CertiFried for a new dock key…");
const QString kNoAnswer = QStringLiteral("Studio did not answer. Try again in a moment.");
const QString kSetUpButton = QStringLiteral("Set up CertiFried docks");
const QString kReconnectButton = QStringLiteral("Reconnect docks");

QMainWindow *mainWindow()
{
	return static_cast<QMainWindow *>(obs_frontend_get_main_window());
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------------
// DockPage

DockPage::DockPage(const std::string &name, bool studioPage, const QString &waitingText, OpenExternal openExternal,
		   QWidget *parent)
	: QWidget(parent),
	  openExternal_(std::move(openExternal)),
	  name_(name),
	  studioPage_(studioPage),
	  waitingText_(waitingText),
	  attempts_(kStartScriptRuns)
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	label_ = new QLabel(this);
	label_->setAlignment(Qt::AlignCenter);
	label_->setWordWrap(true);
	label_->setTextFormat(Qt::PlainText);
	label_->setMargin(16);
	label_->setMinimumSize(80, 40);
	layout->addWidget(label_, 1);

	action_ = new QPushButton(this);
	action_->hide();
	connect(action_, &QPushButton::clicked, this, [this]() {
		if (onAction_) {
			onAction_();
		}
	});
	layout->addWidget(action_, 0, Qt::AlignHCenter);
	layout->addSpacing(8);

	retry_ = new QTimer(this);
	retry_->setSingleShot(true);
	connect(retry_, &QTimer::timeout, this, [this]() {
		if (!isVisible()) {
			retryWhenShown_ = true; // hidden or tabbed away: tried as soon as it shows
			return;
		}
		retryNow();
	});

	start_ = new QTimer(this);
	start_->setInterval(kStartScriptMs);
	connect(start_, &QTimer::timeout, this, [this]() {
		if (!awaiting_ || failed_ || !browser_ || startScript_.empty()) {
			start_->stop();
			return;
		}
		const bool shown = browser_->isVisible();
		if (attempts_.tick(shown)) {
			start_->stop();
			loadFailed();
			return;
		}
		if (shown) {
			browser_->executeJavaScript(startScript_);
		}
	});

	// The guard (pageGuardScript) also runs as obs-browser's startup script at each load end; this installs it earlier,
	// while a page starts loading (idempotent per document).
	guard_ = new QTimer(this);
	guard_->setInterval(100);
	connect(guard_, &QTimer::timeout, this, [this]() {
		if (!browser_ || ++guardRuns_ > 30) {
			guard_->stop();
			return;
		}
		browser_->executeJavaScript(pageGuardScript());
	});

	stall_ = new QTimer(this);
	stall_->setSingleShot(true);
	connect(stall_, &QTimer::timeout, this, &DockPage::checkStarted);

	// A page (not Studio's) that started loading its own site but never set a title is shown anyway. One that never
	// started (its dock is hidden, so obs-browser has not made the browser yet) keeps waiting.
	fallback_ = new QTimer(this);
	fallback_->setSingleShot(true);
	connect(fallback_, &QTimer::timeout, this, [this]() {
		if (awaiting_ && !failed_ && started_ && startScript_.empty()) {
			reveal();
		}
	});

	showStatus(waitingText_);
}

DockPage::~DockPage() = default;

void DockPage::freeze()
{
	frozen_ = true;
	for (QTimer *t : {retry_, fallback_, stall_, start_, guard_}) {
		t->stop();
	}
	awaiting_ = false;
	// Fix round 1 (review I1): hidden explicitly, so no later show (a tab revealed by a removed dock) reaches
	// obs-browser's showEvent, which would queue the making of a browser after the close's barrier.
	if (browser_) {
		browser_->hide();
	}
	for (const QPointer<QCefWidget> &old : retired_) {
		if (old) {
			old->hide();
		}
	}
}

bool DockPage::browserQueued() const
{
	return browser_ && browser_->findChild<QWidget *>(QString(), Qt::FindDirectChildrenOnly) != nullptr;
}

void DockPage::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	if (frozen_) {
		return;
	}
	if (failed_ || retryWhenShown_) {
		// a page that failed while its dock was hidden or tabbed away (or is waiting for its next try): try it now
		retry_->stop();
		retryNow();
	}
}

void DockPage::showStatus(const QString &text)
{
	retry_->stop();
	fallback_->stop();
	stall_->stop();
	start_->stop();
	awaiting_ = false;
	loaded_ = false;
	failed_ = false;
	retryWhenShown_ = false;
	statusText_ = text.isEmpty() ? waitingText_ : text;
	label_->setText(statusText_);
	label_->show();
	if (browser_) {
		// Hidden by size only: the widget stays shown, so obs-browser still creates and loads the page. One pixel, not
		// zero: Qt unmaps a native child window with an empty size.
		browser_->setMaximumHeight(kHiddenHeight);
	}
	emit changed();
}

void DockPage::showAction(const QString &text, std::function<void()> onClick)
{
	onAction_ = std::move(onClick);
	action_->setText(text);
	action_->setEnabled(true);
	action_->show();
}

void DockPage::hideAction()
{
	onAction_ = nullptr;
	action_->hide();
}

void DockPage::open(QCef *cef, QCefCookieManager *cookies, const std::string &url, const std::string &allowedOrigin,
		    const std::string &homeUrl, const std::string &startScript)
{
	if (!cef) {
		showStatus(kNoBrowser);
		return;
	}
	if (frozen_) {
		return; // the app closes
	}
	retry_->stop();
	hideAction();
	cef_ = cef;
	cookies_ = cookies;
	url_ = url;
	allowedOrigin_ = allowedOrigin;
	homeUrl_ = homeUrl;
	startScript_ = startScript;
	attempts_.reset();
	failed_ = false;
	loaded_ = false;
	denied_ = false;
	retryWhenShown_ = false;
	awaiting_ = true;
	started_ = false;
	if (!browser_) {
		if (!makeBrowser()) {
			awaiting_ = false;
			showStatus(kNoBrowser);
			return;
		}
	} else {
		browser_->setMaximumHeight(kHiddenHeight);
		browser_->setURL(url_);
	}
	label_->show();
	fallback_->start(kFallbackMs);
	stall_->start(kStallMs);
	if (startScript_.empty()) {
		start_->stop();
	} else {
		start_->start();
	}
	emit changed();
}

bool DockPage::makeBrowser()
{
	if (frozen_) {
		return false;
	}
	browser_ = cef_ ? cef_->create_widget(this, url_, cookies_) : nullptr;
	if (!browser_) {
		return false;
	}
	browser_->setMaximumHeight(kHiddenHeight);
	browser_->setStartupScript(
		pageGuardScript()); // set once, before the browser exists (obs-browser reads it later)
	auto *box = static_cast<QVBoxLayout *>(layout());
	box->addWidget(browser_, 1);
	// Queued, as the frontend's own browser docks do: obs-browser emits these from CEF's threads. By name, so the
	// connection does not depend on this module's own moc copy of QCefWidget.
	const bool urlOk =
		connect(browser_, SIGNAL(urlChanged(QString)), this, SLOT(onUrl(QString)), Qt::QueuedConnection);
	const bool titleOk =
		connect(browser_, SIGNAL(titleChanged(QString)), this, SLOT(onTitle(QString)), Qt::QueuedConnection);
	if (!urlOk || !titleOk) {
		blog(LOG_WARNING, "[certifried-bridge] the dock '%s' could not follow its page (url %d, title %d)",
		     name_.c_str(), urlOk, titleOk);
	}
	return true;
}

// obs-browser makes the page's browser the first time its widget is shown, once only. When CEF's request context is
// not ready yet the browser is not made at all (no navigation ever starts). A shown page that has not started
// loading after kStallMs gets a new widget (at most kMaxRemakes times).
void DockPage::checkStarted()
{
	if (frozen_ || !awaiting_ || started_ || failed_ || !browser_) {
		return;
	}
	if (!browser_->isVisible()) {
		stall_->start(kStallMs); // a hidden dock: its browser is made when it is shown
		return;
	}
	if (remakes_ >= kMaxRemakes) {
		blog(LOG_WARNING, "[certifried-bridge] the dock '%s' could not start its page", name_.c_str());
		return;
	}
	remakes_++;
	blog(LOG_INFO, "[certifried-bridge] the dock '%s' has not started its page; making its browser again (%d)",
	     name_.c_str(), remakes_);
	// Task 4.4a: a page that has not started is most often one whose browser is still being made: obs-browser's task
	// for it may still wait on CEF's thread, with a raw pointer to this widget. So the old widget is only hidden and
	// cut off now, and deleted once a barrier behind that task ran (browser-settle.hpp). Until then (or if CEF never
	// answers) it stays a hidden child of this page, which goes after the close's own barrier.
	QPointer<QCefWidget> old = browser_;
	browser_ = nullptr;
	retired_.erase(std::remove(retired_.begin(), retired_.end(), nullptr), retired_.end());
	retired_.push_back(old);
	QObject::disconnect(old, nullptr, this, nullptr);
	layout()->removeWidget(old);
	old->hide();
	settleBrowsersThen(this, kRetireSettle, [old](SettleResult result, int) {
		if (old && result != SettleResult::TimedOut) {
			delete old.data();
		}
	});
	if (makeBrowser()) {
		stall_->start(kStallMs);
	}
}

void DockPage::runScript(const std::string &script)
{
	if (browser_ && loaded_) {
		browser_->executeJavaScript(script);
	}
}

// Each dock's own gate: one external launch per 2 s; the rest are dropped, never queued.
void DockPage::requestOpen(const std::string &url)
{
	if (!openExternal_) {
		return;
	}
	if (!gate_.allow(std::chrono::steady_clock::now())) {
		blog(LOG_INFO, "[certifried-bridge] the dock '%s' asked to open another link within 2 s; not opened",
		     name_.c_str());
		return;
	}
	openExternal_(url);
}

void DockPage::leave()
{
	if (onLeave_) {
		onLeave_();
	} else {
		browser_->setURL(homeUrl_);
	}
}

void DockPage::onUrl(const QString &url)
{
	if (!browser_) {
		return;
	}
	const std::string u = url.toStdString(); // may hold a dock key: never logged
	urlEvents_++;
	emit changed();
	const Navigation nav = classifyNavigation(u, allowedOrigin_);
	if (nav == Navigation::Allowed) {
		guardRuns_ = 0;
		guard_->start();
	}
	if (nav == Navigation::Allowed && awaiting_ && !started_) {
		started_ = true;
		stall_->stop();
		blog(LOG_INFO, "[certifried-bridge] the dock '%s' is loading its page", name_.c_str());
		if (!fallback_->isActive()) {
			fallback_->start(kFallbackMs);
		}
	}
	// obs-browser reports a subframe's navigation like the main frame's. The Studio page cannot have frames (its CSP
	// default-src 'none' covers frame-src), and the CertiFried dock pages have none.
	switch (nav) {
	case Navigation::Allowed:
	case Navigation::Blank:
	case Navigation::Ignore:
		return;
	case Navigation::LoadError:
		// obs-browser's error page shows (and would let "Copy URL" copy) the address it failed on: replace it.
		if (awaiting_ || loaded_) {
			loadFailed();
		}
		return;
	case Navigation::External:
		requestOpen(u);
		leave();
		return;
	case Navigation::Blocked:
		blog(LOG_INFO,
		     "[certifried-bridge] the dock '%s' tried to open something that is not a web page; refused",
		     name_.c_str());
		leave();
		return;
	}
}

void DockPage::onTitle(const QString &title)
{
	emit titleSeen(title);
	titleEvents_++;
	const std::string t = title.toStdString();
	if (t.rfind(kOpenRequestPrefix, 0) == 0) {
		// the page's guard asks for a pop-up or middle-clicked link: http(s) only, then the dock's own rule, the 2 s
		// gate and shell.open (openExternal_)
		const std::string url = parseOpenRequest(t);
		if (!url.empty()) {
			requestOpen(url);
		}
		return;
	}
	if (t.rfind(kDockStatePrefix, 0) == 0) {
		if (t == std::string(kDockStatePrefix) + "denied" && !studioPage_ && !denied_) {
			denied_ = true;
			emit deniedPage();
		}
		emit changed();
		return;
	}
	// Never a URL as the title: CEF shows the address (which may hold the token) while a page has none.
	if (!failed_ && t.rfind(kSmokeProbePrefix, 0) != 0 && isPageTitle(t)) {
		pageTitle_ = title;
		if (browser_) {
			// every page this dock shows: pop-ups and middle clicks go through the bridge (pageGuardScript)
			browser_->executeJavaScript(pageGuardScript());
			if (!studioPage_ && t == kDockDeniedTitle) {
				browser_->executeJavaScript(deniedProbeScript());
			}
		}
		if (awaiting_) {
			reveal(); // emits changed()
			return;
		}
	}
	emit changed();
}

void DockPage::reveal()
{
	if (!loggedLoad_ || retries_ > 0) {
		blog(LOG_INFO, "[certifried-bridge] the dock '%s' shows its page", name_.c_str());
		loggedLoad_ = true;
	}
	awaiting_ = false;
	loaded_ = true;
	retries_ = 0;
	fallback_->stop();
	start_->stop();
	statusText_.clear();
	label_->hide();
	hideAction();
	if (browser_) {
		browser_->setMaximumHeight(QWIDGETSIZE_MAX);
	}
	emit changed();
}

void DockPage::loadFailed()
{
	failed_ = true;
	awaiting_ = false;
	loaded_ = false;
	fallback_->stop();
	start_->stop();
	browser_->setURL("about:blank");
	browser_->setMaximumHeight(kHiddenHeight);
	statusText_ = kDidNotLoad;
	label_->setText(statusText_);
	label_->show();
	retryLater();
	emit changed();
}

void DockPage::retryLater()
{
	const int ms = retryDelayMs(retries_++);
	blog(LOG_INFO, "[certifried-bridge] the dock '%s' did not load its page; trying again in %d s", name_.c_str(),
	     ms / 1000);
	retry_->start(ms);
}

void DockPage::retryNow()
{
	if (!browser_ || !failed_) {
		return;
	}
	retryWhenShown_ = false;
	failed_ = false;
	awaiting_ = true;
	started_ = false;
	attempts_.reset();
	browser_->setURL(url_);
	fallback_->start(kFallbackMs);
	stall_->start(kStallMs);
	if (!startScript_.empty()) {
		start_->start();
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Docks

Docks::Docks(Setup setup) : setup_(std::move(setup)), context_(std::make_unique<QObject>())
{
	QFile file(QString::fromStdWString(setup_.memoryFile.wstring()));
	if (file.open(QIODevice::ReadOnly)) {
		memory_ = parseDockMemory(file.read(64 * 1024).toStdString());
	}

	cef_ = obs_browser_init_panel();
	if (!cef_) {
		blog(LOG_WARNING,
		     "[certifried-bridge] obs-browser is not loaded; the CertiFried docks cannot show pages");
	}
	cleanOldStores();

	if (setup_.studio) {
		// The Studio page may hand only CertiFried links to the browser (Electron Studio's rule).
		auto open = setup_.openExternal;
		studio_ = addDock(kStudioDockId, true, kStudioDockTitle, cef_ ? kStudioWaiting : kNoBrowser,
				  [open](const std::string &url) {
					  if (open && studioMayOpenExternally(url)) {
						  open(url);
					  }
				  });
		if (studio_) {
			studio_->setLeaveHandler([this]() {
				blog(LOG_INFO,
				     "[certifried-bridge] the Studio page left its own site; opening Studio again "
				     "with a new session");
				if (studioCookies_) {
					studioCookies_->DeleteCookies(std::string(), std::string());
				}
				openStudio();
			});
			QObject::connect(studio_, &DockPage::titleSeen, studio_, [this](const QString &title) {
				if (!setup_.smoke) {
					return;
				}
				nlohmann::json answer = parseSmokeProbeTitle(title.toStdString());
				if (!answer.is_discarded()) {
					std::lock_guard<std::mutex> lock(setup_.smoke->mutex);
					setup_.smoke->probe = std::move(answer);
				}
			});
			if (QDockWidget *dock = dockWidget(kStudioDockId)) {
				QObject::connect(dock, &QDockWidget::visibilityChanged, studio_,
						 [this](bool) { updateSmoke(); });
			}
		}
	}
	for (const ServerDock &d : memory_.serverDocks) {
		if (DockPage *page =
			    addDock(serverDockObjectName(d.id), false, d.title, cef_ ? kServerWaiting : kNoBrowser)) {
			server_[d.id] = ServerEntry{d.title, std::string(), page};
		}
	}
	updateSmoke();
}

Docks::~Docks()
{
	close();
}

// Betas up to 33.0.3-cf.57 kept the docks' storage on disk, where Chromium wrote visited addresses (with the token or
// a dock key) to History, Top Sites and obs-browser's shared segmentation_platform\ukm_db. The stores are in memory
// now; what those betas left is deleted here, before CEF runs (obs-browser starts it on first use, after this).
void Docks::cleanOldStores()
{
	if (setup_.obsBrowserDir.empty()) {
		return;
	}
	std::error_code ec;
	int removed = 0;
	for (const char *store : {kStudioCookies, kServerCookies}) {
		const auto dir = setup_.obsBrowserDir / store;
		if (std::filesystem::exists(dir, ec)) {
			removed += (int)std::filesystem::remove_all(dir, ec) > 0;
		}
	}
	if (!memory_.ukmCleaned && (!cef_ || !cef_->initialized())) {
		const auto ukm = setup_.obsBrowserDir / L"segmentation_platform" / L"ukm_db";
		ec.clear();
		std::filesystem::remove_all(ukm, ec);
		if (!ec) {
			memory_.ukmCleaned = true; // a metrics cache: nothing anyone sees is lost
			saveMemory();
		}
	}
	if (removed) {
		blog(LOG_INFO, "[certifried-bridge] cleared the CertiFried docks' old on-disk browser storage");
	}
}

DockPage *Docks::addDock(const std::string &id, bool studioPage, const std::string &title, const QString &waiting,
			 DockPage::OpenExternal openExternal)
{
	auto *page =
		new DockPage(id, studioPage, waiting, openExternal ? std::move(openExternal) : setup_.openExternal);
	page->setMinimumSize(80, 80);
	if (!obs_frontend_add_dock_by_id(id.c_str(), title.c_str(), page)) {
		blog(LOG_WARNING, "[certifried-bridge] the dock '%s' could not be added", id.c_str());
		delete page;
		return nullptr;
	}
	QObject::connect(page, &DockPage::changed, page, [this]() { updateSmoke(); });
	if (!studioPage) {
		QObject::connect(page, &DockPage::deniedPage, page, [this, page]() {
			for (auto &entry : server_) {
				if (entry.second.page == page) {
					blog(LOG_INFO,
					     "[certifried-bridge] the CertiFried dock '%s' says its dock key was "
					     "replaced or removed",
					     entry.first.c_str());
					showDenied(entry.second);
				}
			}
		});
	}
	return page;
}

QDockWidget *Docks::dockWidget(const std::string &id) const
{
	QMainWindow *main = mainWindow();
	return main ? main->findChild<QDockWidget *>(QString::fromStdString(id), Qt::FindDirectChildrenOnly) : nullptr;
}

void Docks::finishedLoading()
{
	// Start CEF and make the private stores now, so that their request contexts are ready before a page opens.
	if (studio_ || !server_.empty()) {
		whenBrowserReady([this]() {
			if (studio_) {
				cookies(studioCookies_, kStudioCookies);
			}
			cookies(serverCookies_, kServerCookies);
		});
	}
	loaded_ = true;
	placeServerDocks({});
	if (!studio_ || memory_.studioPlaced) {
		return;
	}
	QDockWidget *dock = dockWidget(kStudioDockId);
	QMainWindow *main = mainWindow();
	if (!dock || !main) {
		return;
	}
	// The first time only: like a new custom browser dock in OBS, a floating window over the main window. From then
	// on the dock layout OBS saves decides.
	const QRect screen = (main->screen() ? main->screen() : QGuiApplication::primaryScreen())->availableGeometry();
	const QSize size(std::min(1100, screen.width() * 9 / 10), std::min(760, screen.height() * 9 / 10));
	dock->setFloating(true);
	dock->resize(size);
	QRect frame(QPoint(0, 0), size);
	frame.moveCenter(main->frameGeometry().center());
	frame.moveLeft(std::clamp(frame.left(), screen.left(), std::max(screen.left(), screen.right() - size.width())));
	frame.moveTop(std::clamp(frame.top(), screen.top(), std::max(screen.top(), screen.bottom() - size.height())));
	dock->move(frame.topLeft());
	dock->show();
	dock->raise();
	blog(LOG_INFO, "[certifried-bridge] first start with the Studio dock: shown as a window over the main window");
	memory_.studioPlaced = true;
	saveMemory();
	updateSmoke();
}

void Docks::engineStatus(const EngineStatus &status)
{
	if (!studio_ || closed_ || status.state == EngineState::Ready) {
		return; // Ready: engine.ready opens the page
	}
	studio_->showStatus(QString::fromStdString(status.text));
}

void Docks::engineReady(int port, const std::string &token)
{
	if (!studio_ || closed_) {
		return;
	}
	if (studioStartUrl(port).empty() || studioAuthScript(port, token).empty()) {
		blog(LOG_WARNING, "[certifried-bridge] studio-engine gave no usable page port; the Studio dock waits");
		return;
	}
	studioPort_ = port;
	studioToken_ = token;
	addSecret(token);
	openStudio();
}

void Docks::openStudio()
{
	if (!studio_ || closed_ || !cef_ || !studioPort_) {
		return;
	}
	studio_->showStatus(kStudioOpening);
	QPointer<DockPage> page = studio_;
	const int port = studioPort_;
	whenBrowserReady([this, page, port]() {
		if (!page || closed_ || port != studioPort_) {
			return; // a newer engine.ready came first
		}
		QCefCookieManager *store = cookies(studioCookies_, kStudioCookies);
		if (!store) {
			page->showStatus(
				kStudioNoStore); // never in the shared store; the next engine.ready tries again
			return;
		}
		page->open(cef_, store, studioStartUrl(port), studioOrigin(port), studioPageUrl(port),
			   studioAuthScript(port, studioToken_));
		blog(LOG_INFO, "[certifried-bridge] the Studio dock opens Studio's page on port %d (private storage)",
		     port);
	});
}

void Docks::setServerDocks(const std::vector<ServerDock> &docks, const std::string &notice)
{
	if (closed_) {
		return;
	}
	notice_ = notice;
	reconnecting_ = false;
	std::set<std::string> remembered;
	for (const ServerDock &d : memory_.serverDocks) {
		remembered.insert(d.id);
	}
	std::set<std::string> fresh;
	std::set<std::string> keep;
	for (const ServerDock &d : docks) {
		keep.insert(d.id);
		addSecret(dockKeyOf(d.url));
		auto it = server_.find(d.id);
		if (it == server_.end() || !it->second.page) {
			if (it != server_.end()) {
				obs_frontend_remove_dock(serverDockObjectName(d.id).c_str());
				server_.erase(it);
			}
			DockPage *page =
				addDock(serverDockObjectName(d.id), false, d.title, cef_ ? kServerWaiting : kNoBrowser);
			if (!page) {
				continue;
			}
			it = server_.emplace(d.id, ServerEntry{d.title, std::string(), page}).first;
			if (!remembered.count(d.id)) {
				fresh.insert(d.id);
			}
			blog(LOG_INFO, "[certifried-bridge] added the CertiFried dock '%s'", d.id.c_str());
		} else if (it->second.title != d.title) {
			if (QDockWidget *dock = dockWidget(serverDockObjectName(d.id))) {
				dock->setWindowTitle(QString::fromStdString(d.title));
			}
			it->second.title = d.title;
		}
		ServerEntry &entry = it->second;
		if (!cef_) {
			continue;
		}
		if (d.url.empty()) {
			entry.url.clear();
			showNotSetUp(entry);
			continue;
		}
		if (entry.url == d.url) {
			if (entry.page->denied()) {
				showDenied(
					entry); // the same key again (a reconnect that failed): its notice, the button again
			}
			continue;
		}
		entry.url = d.url;
		QPointer<DockPage> page = entry.page;
		page->showStatus(kOpening);
		const std::string url = d.url; // holds the dock key: never logged
		whenBrowserReady([this, page, url]() {
			if (!page || closed_) {
				return;
			}
			QCefCookieManager *store = cookies(serverCookies_, kServerCookies);
			if (!store) {
				page->showStatus(kServerNoStore);
				return;
			}
			page->open(cef_, store, url, urlOrigin(url), url);
		});
	}
	for (auto it = server_.begin(); it != server_.end();) {
		if (keep.count(it->first)) {
			++it;
			continue;
		}
		blog(LOG_INFO, "[certifried-bridge] removed the CertiFried dock '%s'", it->first.c_str());
		obs_frontend_remove_dock(serverDockObjectName(it->first).c_str());
		// made again later, it is a new dock (its place in the layout went with it)
		memory_.placed.erase(std::remove(memory_.placed.begin(), memory_.placed.end(), it->first),
				     memory_.placed.end());
		placedNow_.erase(std::remove(placedNow_.begin(), placedNow_.end(), it->first), placedNow_.end());
		it = server_.erase(it);
	}

	memory_.serverDocks.clear();
	for (const ServerDock &d : docks) {
		if (server_.count(d.id)) {
			memory_.serverDocks.push_back({d.id, d.title, std::string()});
		}
	}
	saveMemory();
	placeServerDocks(fresh);
	updateSmoke();
}

void Docks::placeServerDocks(const std::set<std::string> &fresh)
{
	QMainWindow *main = mainWindow();
	if (!loaded_ || closed_ || !main) {
		return; // before OBS restored its layout: finishedLoading does it
	}
	// a new dock goes into the tab group of a CertiFried dock already docked (the first one, in Studio's order)
	QDockWidget *tabWith = nullptr;
	for (const ServerDock &d : memory_.serverDocks) {
		QDockWidget *dock = isSettled(memory_, placedNow_, d.id) ? dockWidget(serverDockObjectName(d.id))
									 : nullptr;
		if (dock && !dock->isFloating() && main->dockWidgetArea(dock) != Qt::NoDockWidgetArea) {
			tabWith = dock;
			break;
		}
	}
	QDockWidget *firstNew = nullptr;
	for (const ServerDock &d : memory_.serverDocks) {
		const auto entry = server_.find(d.id);
		QDockWidget *dock = dockWidget(serverDockObjectName(d.id));
		if (isSettled(memory_, placedNow_, d.id) || entry == server_.end() || !entry->second.page || !dock) {
			continue;
		}
		const InheritResult result = inheritDockPlace(main, dock, inheritCandidates(memory_, d.id, d.title),
							      takenCustomDocks(memory_, d.id));
		if (result == InheritResult::CustomStillThere) {
			continue; // the custom dock it replaces is still there (taken out at exit): asked again next start
		}
		if (result == InheritResult::Inherited) {
			blog(LOG_INFO,
			     "[certifried-bridge] the CertiFried dock '%s' took the place of the custom dock it replaces",
			     d.id.c_str());
		} else if (fresh.count(d.id) && !setup_.smoke) {
			placeDockDefault(main, dock, tabWith);
			tabWith = tabWith ? tabWith : dock;
			firstNew = firstNew ? firstNew : dock;
			blog(LOG_INFO, "[certifried-bridge] the new CertiFried dock '%s' is docked on the right",
			     d.id.c_str());
		}
		// saved at the clean exit, with the layout that holds the place (savePlaces): a crash before then lets the
		// next start take the place again
		notePlaced(placedNow_, d.id);
	}
	if (firstNew) {
		firstNew->raise(); // the first one's tab in front
	}
}

void Docks::savePlaces()
{
	if (placedNow_.empty()) {
		return;
	}
	commitPlaced(memory_, placedNow_);
	saveMemory();
}

void Docks::showNotSetUp(ServerEntry &entry)
{
	if (!entry.page) {
		return;
	}
	entry.page->showStatus(notice_.empty() ? kNotSetUp : QString::fromStdString(notice_));
	entry.page->showAction(kSetUpButton, [this]() { askReconnect(); });
}

void Docks::showDenied(ServerEntry &entry)
{
	if (!entry.page) {
		return;
	}
	entry.page->showStatus(notice_.empty() ? kDenied
					       : kDenied + QStringLiteral("\n") + QString::fromStdString(notice_));
	entry.page->showAction(kReconnectButton, [this]() { askReconnect(); });
}

// The person's explicit request for a new dock key (Studio never makes one on its own). Studio answers with docks.set:
// new addresses, or the same ones with a notice saying why not.
void Docks::askReconnect()
{
	if (reconnecting_ || closed_) {
		return;
	}
	reconnecting_ = true;
	for (auto &entry : server_) {
		if (entry.second.page && (entry.second.url.empty() || entry.second.page->denied())) {
			entry.second.page->hideAction();
			entry.second.page->showStatus(kAsking);
		}
	}
	blog(LOG_INFO, "[certifried-bridge] asked Studio for a new CertiFried dock key (the person chose it)");
	if (setup_.reconnect) {
		setup_.reconnect();
	}
	QTimer::singleShot(kReconnectWaitMs, context_.get(), [this]() {
		if (!reconnecting_ || closed_) {
			return;
		}
		reconnecting_ = false;
		notice_ = kNoAnswer.toStdString();
		for (auto &entry : server_) {
			if (entry.second.url.empty()) {
				showNotSetUp(entry.second);
			} else if (entry.second.page && entry.second.page->denied()) {
				showDenied(entry.second);
			}
		}
	});
}

void Docks::showStudio()
{
	QMainWindow *main = mainWindow();
	if (!main || closed_) {
		return;
	}
	if (!main->isVisible()) {
		// Hidden in the tray: the tray icon's own click brings it back (and turns the preview on again).
		const auto trays = main->findChildren<QSystemTrayIcon *>();
		if (!trays.isEmpty()) {
			emit trays.first()->activated(QSystemTrayIcon::Trigger);
		}
		if (!main->isVisible()) {
			main->show();
		}
	}
	if (main->isMinimized()) {
		main->setWindowState((main->windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
	}
	main->raise();
	main->activateWindow();

	if (QDockWidget *dock = dockWidget(kStudioDockId)) {
		dock->show();
		dock->raise(); // also brings its tab to the front when it shares a dock area
		if (dock->isFloating()) {
			dock->activateWindow();
		}
	}
}

void Docks::runSmokeProbe(bool startHelper)
{
	if (setup_.smoke && studio_ && studio_->loaded()) {
		studio_->runScript(smokeProbeScript(startHelper));
	}
}

void Docks::showServerDock(const std::string &id)
{
	if (QDockWidget *dock = dockWidget(serverDockObjectName(id))) {
		dock->show();
	}
}

bool Docks::openSmokeDocks(const std::string &url, std::uint32_t busyMs,
			   std::function<void(bool busy, int docks, bool tabbed)> then)
{
	if (closed_ || !cef_ || !smoke_.empty()) {
		return false;
	}
	whenBrowserReady([this, url, busyMs, then = std::move(then)]() {
		auto finish = [then](bool busy, int docks, bool tabbed) {
			try {
				if (then) {
					then(busy, docks, tabbed);
				}
			} catch (...) {
				blog(LOG_WARNING, "[certifried-bridge] the smoke test docks' next step failed");
			}
		};
		QCefCookieManager *store = cookies(serverCookies_, kServerCookies); // private, in memory only
		QMainWindow *main = mainWindow();
		DockPage *front = nullptr, *behind = nullptr;
		if (store && main && !closed_) {
			front = addDock(kSmokeDockId, false, "CertiFried smoke test: a page that never answers", kOpening);
			behind = addDock(kSmokeTabDockId, false, "CertiFried smoke test: the tab behind", kOpening);
		}
		QDockWidget *frontDock = front ? dockWidget(kSmokeDockId) : nullptr;
		QDockWidget *behindDock = behind ? dockWidget(kSmokeTabDockId) : nullptr;
		if (!frontDock || !behindDock) {
			finish(false, 0, false);
			return;
		}
		smoke_ = {front, behind};
		for (QDockWidget *d : {frontDock, behindDock}) {
			d->setFloating(false);
			main->addDockWidget(Qt::RightDockWidgetArea, d);
			d->show();
		}
		main->tabifyDockWidget(frontDock, behindDock);
		// Once the layout has settled: the front tab raised; then CEF's thread busy and both docks' browsers, whose
		// making is queued behind the busy task. (Fix round 1: Qt keeps the content of a tab behind visible, measured
		// locally, so its browser is made too; review I1's "never shown" tab does not arise here.)
		QPointer<DockPage> f = front, bh = behind;
		QPointer<QDockWidget> fd = frontDock;
		QTimer::singleShot(300, context_.get(), [fd]() {
			if (fd) {
				fd->raise();
			}
		});
		QTimer::singleShot(800, context_.get(), [this, f, bh, store, url, busyMs, finish]() {
			if (closed_ || !f || !bh) {
				finish(false, 0, false);
				return;
			}
			QMainWindow *m = mainWindow();
			QDockWidget *fdock = dockWidget(kSmokeDockId), *bdock = dockWidget(kSmokeTabDockId);
			const bool tabbed = m && fdock && bdock && m->tabifiedDockWidgets(fdock).contains(bdock);
			smokeBusy_ = postCefBarrier(busyMs);
			f->open(cef_, store, url, urlOrigin(url), url);
			bh->open(cef_, store, url, urlOrigin(url), url);
			const int made = (f->hasBrowser() ? 1 : 0) + (bh->hasBrowser() ? 1 : 0);
			finish(smokeBusy_ != nullptr, made, tabbed);
		});
	});
	return true;
}

void Docks::close()
{
	if (closed_) {
		return;
	}
	closed_ = true;
	pending_.clear();
	if (cefPoll_) {
		delete cefPoll_.data();
	}
	// CI's test docks (openSmokeDocks): how many browser makings are still queued behind the busy task as the close
	// begins (CEF runs its tasks in order, so one queued while the busy task has not run yet has not run either).
	if (!smoke_.empty()) {
		const bool busyRan = smokeBusy_ && smokeBusy_->load(std::memory_order_acquire);
		int pending = 0;
		for (const QPointer<DockPage> &page : smoke_) {
			pending += page && !busyRan && page->browserQueued() ? 1 : 0;
		}
		blog(LOG_INFO,
		     "[certifried-bridge] first run: test: %d browser dock(s) still waiting on CEF's thread as the close "
		     "begins",
		     pending);
	}
	// Task 4.4a: no page makes a browser from here on, its browser widgets are hidden (fix round 1, review I1), and none
	// of the docks' browser widgets goes while obs-browser's task that makes its browser still waits on CEF's thread
	// (browser-settle.hpp). Only while Qt runs on this thread.
	std::vector<DockPage *> pages;
	if (studio_) {
		pages.push_back(studio_.data());
	}
	for (const QPointer<DockPage> &page : smoke_) {
		if (page) {
			pages.push_back(page.data());
		}
	}
	for (const auto &entry : server_) {
		if (entry.second.page) {
			pages.push_back(entry.second.page.data());
		}
	}
	for (DockPage *page : pages) {
		page->freeze();
	}
	if (cef_ && qApp && QThread::currentThread() == qApp->thread() && !QCoreApplication::closingDown()) {
		int rounds = 0, widgets = 0;
		const SettleResult settled = settleBrowsersNow(kCloseSettle, &rounds, &widgets);
		blog(settled == SettleResult::TimedOut ? LOG_WARNING : LOG_INFO,
		     "[certifried-bridge] browser docks at the close: %s (%d round(s), %d browser widget(s))",
		     settleResultName(settled), rounds, widgets);
	}
	// Removing a dock deletes it, and its QCefWidget closes its browser while CEF still runs (as OBS does for its
	// own browser docks before shutdown).
	for (const auto &entry : server_) {
		obs_frontend_remove_dock(serverDockObjectName(entry.first).c_str());
	}
	server_.clear();
	if (studio_) {
		obs_frontend_remove_dock(kStudioDockId);
	}
	studio_ = nullptr;
	// The front test dock first: removing it reveals the tab behind (review I1's case).
	if (!smoke_.empty()) {
		obs_frontend_remove_dock(kSmokeDockId);
		obs_frontend_remove_dock(kSmokeTabDockId);
	}
	smoke_.clear();
	for (QCefCookieManager **store : {&studioCookies_, &serverCookies_}) {
		if (*store) {
			delete *store; // in memory only: nothing to flush
			*store = nullptr;
		}
	}
	delete cef_;
	cef_ = nullptr;
	studioToken_.clear();
	updateSmoke();
}

void Docks::whenBrowserReady(std::function<void()> fn)
{
	if (!cef_ || closed_) {
		return;
	}
	if (cef_->initialized()) {
		fn();
		return;
	}
	pending_.push_back(std::move(fn));
	if (cefPoll_) {
		return;
	}
	// CEF starts on its own thread: poll for it instead of blocking the Qt thread in wait_for_browser_init().
	cef_->init_browser();
	cefPoll_ = new QTimer(context_.get());
	cefPoll_->setInterval(100);
	QObject::connect(cefPoll_, &QTimer::timeout, cefPoll_, [this]() {
		if (closed_ || !cef_ || !cef_->initialized()) {
			return;
		}
		cef_->wait_for_browser_init(); // already started: returns at once
		cefPoll_->deleteLater();
		cefPoll_ = nullptr;
		auto run = std::move(pending_);
		pending_.clear();
		for (auto &f : run) {
			f();
		}
	});
	cefPoll_->start();
}

// A private store: obs-browser's create_cookie_manager makes a request context on disk under plugin_config/obs-browser;
// SetStoragePath("") then replaces it with one whose cache_path is empty, which CEF keeps in memory only (incognito:
// no History, Top Sites, cookies file or metrics on disk). FlushStore() is false when that context has no cookie
// manager (CEF could not make it): the store is then refused, never replaced by the shared one.
QCefCookieManager *Docks::cookies(QCefCookieManager *&slot, const char *storage)
{
	if (!slot && cef_) {
		QCefCookieManager *store = cef_->create_cookie_manager(storage, false);
		if (store) {
			store->SetStoragePath(std::string(), false);
			if (!store->FlushStore()) {
				delete store;
				store = nullptr;
			}
		}
		if (!store) {
			blog(LOG_WARNING, "[certifried-bridge] the private browser storage '%s' could not be made",
			     storage);
		}
		slot = store;
	}
	return slot;
}

void Docks::saveMemory()
{
	QSaveFile file(QString::fromStdWString(setup_.memoryFile.wstring()));
	const std::string text = dockMemoryText(memory_);
	if (!file.open(QIODevice::WriteOnly) || file.write(text.data(), (qint64)text.size()) != (qint64)text.size() ||
	    !file.commit()) {
		blog(LOG_WARNING, "[certifried-bridge] docks.json could not be saved");
	}
}

void Docks::addSecret(const std::string &secret)
{
	if (!setup_.smoke || secret.empty()) {
		return;
	}
	const QByteArray hash = QCryptographicHash::hash(QByteArray::fromStdString(secret), QCryptographicHash::Sha256);
	std::lock_guard<std::mutex> lock(setup_.smoke->mutex);
	setup_.smoke->secretHashes.insert(hash.toHex().toStdString());
}

void Docks::updateSmoke()
{
	if (!setup_.smoke) {
		return;
	}
	QDockWidget *dock = studio_ ? dockWidget(kStudioDockId) : nullptr;
	std::vector<DockSmokeState::Server> serverDocks;
	for (const auto &entry : server_) {
		if (dockWidget(serverDockObjectName(entry.first))) {
			serverDocks.push_back({serverDockObjectName(entry.first),
					       entry.second.page && entry.second.page->loaded(),
					       entry.second.page && entry.second.page->denied()});
		}
	}
	std::lock_guard<std::mutex> lock(setup_.smoke->mutex);
	setup_.smoke->serverDocks = std::move(serverDocks);
	setup_.smoke->studioDock = dock != nullptr;
	setup_.smoke->visible = dock && dock->isVisible();
	setup_.smoke->loaded = studio_ && studio_->loaded();
	setup_.smoke->pageTitle = studio_ ? studio_->pageTitle().toStdString() : std::string();
	setup_.smoke->status = studio_ ? studio_->statusText().toStdString() : std::string();
	setup_.smoke->urlEvents = studio_ ? studio_->urlEvents() : 0;
	setup_.smoke->titleEvents = studio_ ? studio_->titleEvents() : 0;
	setup_.smoke->browser = studio_ && studio_->hasBrowser();
}

} // namespace cf
