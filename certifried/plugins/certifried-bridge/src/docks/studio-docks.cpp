#include "docks/studio-docks.hpp"

#include <browser-panel.hpp>
#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QDockWidget>
#include <QFile>
#include <QGuiApplication>
#include <QLabel>
#include <QMainWindow>
#include <QSaveFile>
#include <QScreen>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

namespace cf {

namespace {

constexpr int kFallbackMs = 8000; // a page that never sets a title of its own is shown after this
constexpr int kRetryFirstMs = 5000;
constexpr int kHiddenHeight = 1; // the page's widget while the status text shows
constexpr int kStallMs = 4000;   // a shown page that has not started loading by then gets its browser made again
constexpr int kMaxRemakes = 5;
constexpr int kStartScriptMs = 250;
constexpr int kStartScriptRuns = 60; // 15 s
constexpr int kRetryMaxMs = 60000;
constexpr const char *kStudioCookies = "certifried_studio_dock";
constexpr const char *kServerCookies = "certifried_server_docks";

const QString kOpening = QStringLiteral("Opening…");
const QString kStudioOpening = QStringLiteral("Opening Studio…");
const QString kStudioWaiting = QStringLiteral("Studio is starting…");
const QString kNoBrowser = QStringLiteral("This dock needs the app's browser module, which did not load.");
const QString kServerWaiting =
	QStringLiteral("Waiting for Studio. Studio fills this dock once it is connected to CertiFried.");
const QString kDidNotLoad = QStringLiteral("This page did not load. Trying again…");

QMainWindow *mainWindow()
{
	return static_cast<QMainWindow *>(obs_frontend_get_main_window());
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------------
// DockPage

DockPage::DockPage(const std::string &name, const QString &waitingText, OpenExternal openExternal, QWidget *parent)
	: QWidget(parent),
	  openExternal_(std::move(openExternal)),
	  name_(name),
	  waitingText_(waitingText)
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

	retry_ = new QTimer(this);
	retry_->setSingleShot(true);
	connect(retry_, &QTimer::timeout, this, [this]() {
		if (!browser_ || !failed_) {
			return;
		}
		failed_ = false;
		awaiting_ = true;
		started_ = false;
		browser_->setURL(url_);
		fallback_->start(kFallbackMs);
		if (!startScript_.empty()) {
			startRuns_ = 0;
			start_->start();
		}
	});

	start_ = new QTimer(this);
	start_->setInterval(kStartScriptMs);
	connect(start_, &QTimer::timeout, this, [this]() {
		if (!awaiting_ || failed_ || !browser_ || startScript_.empty()) {
			start_->stop();
			return;
		}
		if (++startRuns_ > kStartScriptRuns) {
			start_->stop();
			loadFailed();
			return;
		}
		browser_->executeJavaScript(startScript_);
	});

	stall_ = new QTimer(this);
	stall_->setSingleShot(true);
	connect(stall_, &QTimer::timeout, this, &DockPage::checkStarted);

	fallback_ = new QTimer(this);
	fallback_->setSingleShot(true);
	// A page that started loading its own site but never set a title is shown anyway. One that never started (its
	// dock is hidden, so obs-browser has not made the browser yet) keeps waiting: its first title shows it.
	connect(fallback_, &QTimer::timeout, this, [this]() {
		if (awaiting_ && !failed_ && started_ && startScript_.empty()) {
			reveal();
		}
	});

	showStatus(waitingText_);
}

DockPage::~DockPage() = default;

void DockPage::showStatus(const QString &text)
{
	retry_->stop();
	fallback_->stop();
	stall_->stop();
	start_->stop();
	awaiting_ = false;
	loaded_ = false;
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

void DockPage::open(QCef *cef, QCefCookieManager *cookies, const std::string &url, const std::string &allowedOrigin,
		    const std::string &homeUrl, const std::string &startScript)
{
	if (!cef) {
		showStatus(kNoBrowser);
		return;
	}
	retry_->stop();
	cef_ = cef;
	cookies_ = cookies;
	url_ = url;
	allowedOrigin_ = allowedOrigin;
	homeUrl_ = homeUrl;
	startScript_ = startScript;
	startRuns_ = 0;
	failed_ = false;
	loaded_ = false;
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
	browser_ = cef_ ? cef_->create_widget(this, url_, cookies_) : nullptr;
	if (!browser_) {
		return false;
	}
	browser_->setMaximumHeight(kHiddenHeight);
	layout()->addWidget(browser_);
	static_cast<QVBoxLayout *>(layout())->setStretchFactor(browser_, 1);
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

// obs-browser makes the page's browser the first time its widget is shown, once only. When the cookie store is new,
// CEF may not have its request context ready yet and the browser is not made at all (no navigation ever starts).
// A shown page that has not started loading after kStallMs gets a new widget (at most kMaxRemakes times).
void DockPage::checkStarted()
{
	if (!awaiting_ || started_ || failed_ || !browser_) {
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
	delete browser_;
	browser_ = nullptr;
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

void DockPage::onUrl(const QString &url)
{
	if (!browser_) {
		return;
	}
	const std::string u = url.toStdString(); // may hold the token: never logged
	urlEvents_++;
	emit changed();
	const Navigation nav = classifyNavigation(u, allowedOrigin_);
	if (nav == Navigation::Allowed && awaiting_ && !started_) {
		started_ = true;
		stall_->stop();
		blog(LOG_INFO, "[certifried-bridge] the dock '%s' is loading its page", name_.c_str());
		if (!fallback_->isActive()) {
			fallback_->start(kFallbackMs);
		}
	}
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
		if (openExternal_) {
			openExternal_(u);
		}
		browser_->setURL(homeUrl_);
		return;
	case Navigation::Blocked:
		blog(LOG_INFO,
		     "[certifried-bridge] the dock '%s' tried to open something that is not a web page; refused",
		     name_.c_str());
		browser_->setURL(homeUrl_);
		return;
	}
}

void DockPage::onTitle(const QString &title)
{
	emit titleSeen(title);
	titleEvents_++;
	const std::string t = title.toStdString();
	// Never a URL as the title: CEF shows the address (which may hold the token) while a page has none.
	if (!failed_ && t.rfind(kSmokeProbePrefix, 0) != 0 && isPageTitle(t)) {
		pageTitle_ = title;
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
	const int ms = std::min(kRetryMaxMs, kRetryFirstMs << std::min(retries_, 4));
	retries_++;
	blog(LOG_INFO, "[certifried-bridge] the dock '%s' did not load its page; trying again in %d s", name_.c_str(),
	     ms / 1000);
	retry_->start(ms);
}

// ---------------------------------------------------------------------------------------------------------------------
// Docks

Docks::Docks(Setup setup) : setup_(std::move(setup))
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

	if (setup_.studio) {
		// The Studio page may hand only CertiFried links to the browser (Electron Studio's rule).
		auto open = setup_.openExternal;
		studio_ = addDock(kStudioDockId, kStudioDockTitle, cef_ ? kStudioWaiting : kNoBrowser,
				  [open](const std::string &url) {
					  if (open && studioMayOpenExternally(url)) {
						  open(url);
					  }
				  });
		if (studio_) {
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
		if (DockPage *page = addDock(serverDockObjectName(d.id), d.title, cef_ ? kServerWaiting : kNoBrowser)) {
			server_[d.id] = ServerEntry{d.title, std::string(), page};
		}
	}
	updateSmoke();
}

Docks::~Docks()
{
	close();
}

DockPage *Docks::addDock(const std::string &id, const std::string &title, const QString &waiting,
			 DockPage::OpenExternal openExternal)
{
	auto *page = new DockPage(id, waiting, openExternal ? std::move(openExternal) : setup_.openExternal);
	page->setMinimumSize(80, 80);
	if (!obs_frontend_add_dock_by_id(id.c_str(), title.c_str(), page)) {
		blog(LOG_WARNING, "[certifried-bridge] the dock '%s' could not be added", id.c_str());
		delete page;
		return nullptr;
	}
	QObject::connect(page, &DockPage::changed, page, [this]() { updateSmoke(); });
	return page;
}

QDockWidget *Docks::dockWidget(const std::string &id) const
{
	QMainWindow *main = mainWindow();
	return main ? main->findChild<QDockWidget *>(QString::fromStdString(id), Qt::FindDirectChildrenOnly) : nullptr;
}

void Docks::finishedLoading()
{
	// Start CEF and make the cookie stores now, so that their request contexts are ready before the first page opens.
	if (studio_ || !server_.empty()) {
		whenBrowserReady([this]() {
			if (studio_ && cookies(studioCookies_, kStudioCookies)) {
				// Session cookies of an engine that is gone are worth nothing; none is left from an earlier run.
				studioCookies_->DeleteCookies(std::string(), std::string());
			}
			cookies(serverCookies_, kServerCookies);
		});
	}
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
	const std::string url = studioStartUrl(port);
	const std::string script = studioAuthScript(port, token); // holds the token: never logged
	if (url.empty() || script.empty()) {
		blog(LOG_WARNING, "[certifried-bridge] studio-engine gave no usable page port; the Studio dock waits");
		return;
	}
	if (!cef_) {
		return;
	}
	studioPort_ = port;
	studio_->showStatus(kStudioOpening);
	QPointer<DockPage> page = studio_;
	whenBrowserReady([this, page, url, script, port]() {
		if (!page || closed_ || port != studioPort_) {
			return; // a newer engine.ready came first
		}
		QCefCookieManager *store = cookies(studioCookies_, kStudioCookies);
		page->open(cef_, store, url, studioOrigin(port), studioPageUrl(port), script);
		blog(LOG_INFO,
		     "[certifried-bridge] the Studio dock opens Studio's page on port %d (own cookie store: %s)", port,
		     store ? "yes" : "no");
	});
}

void Docks::setServerDocks(const std::vector<ServerDock> &docks)
{
	if (closed_) {
		return;
	}
	std::set<std::string> keep;
	for (const ServerDock &d : docks) {
		keep.insert(d.id);
		auto it = server_.find(d.id);
		if (it == server_.end() || !it->second.page) {
			if (it != server_.end()) {
				obs_frontend_remove_dock(serverDockObjectName(d.id).c_str());
				server_.erase(it);
			}
			DockPage *page =
				addDock(serverDockObjectName(d.id), d.title, cef_ ? kServerWaiting : kNoBrowser);
			if (!page) {
				continue;
			}
			it = server_.emplace(d.id, ServerEntry{d.title, std::string(), page}).first;
			blog(LOG_INFO, "[certifried-bridge] added the CertiFried dock '%s'", d.id.c_str());
		} else if (it->second.title != d.title) {
			if (QDockWidget *dock = dockWidget(serverDockObjectName(d.id))) {
				dock->setWindowTitle(QString::fromStdString(d.title));
			}
			it->second.title = d.title;
		}
		if (it->second.url == d.url || !cef_) {
			continue;
		}
		it->second.url = d.url;
		QPointer<DockPage> page = it->second.page;
		page->showStatus(kOpening);
		const std::string url = d.url; // holds the dock key: never logged
		whenBrowserReady([this, page, url]() {
			if (!page || closed_) {
				return;
			}
			QCefCookieManager *store = cookies(serverCookies_, kServerCookies);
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
		it = server_.erase(it);
	}

	memory_.serverDocks.clear();
	for (const ServerDock &d : docks) {
		if (server_.count(d.id)) {
			memory_.serverDocks.push_back({d.id, d.title, std::string()});
		}
	}
	saveMemory();
	updateSmoke();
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

void Docks::runSmokeProbe()
{
	if (setup_.smoke && studio_ && studio_->loaded()) {
		studio_->runScript(smokeProbeScript());
	}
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
	if (studioCookies_) {
		studioCookies_->DeleteCookies(std::string(), std::string()); // Studio's session cookie (cf_t_<port>)
	}
	for (QCefCookieManager **store : {&studioCookies_, &serverCookies_}) {
		if (*store) {
			(*store)->FlushStore();
			delete *store;
			*store = nullptr;
		}
	}
	delete cef_;
	cef_ = nullptr;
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
	cefPoll_ = new QTimer(mainWindow());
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

QCefCookieManager *Docks::cookies(QCefCookieManager *&slot, const char *storage)
{
	if (!slot && cef_) {
		slot = cef_->create_cookie_manager(storage, false);
		if (!slot) {
			blog(LOG_WARNING,
			     "[certifried-bridge] the cookie store '%s' could not be made; the dock uses the shared one",
			     storage);
		}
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

void Docks::updateSmoke()
{
	if (!setup_.smoke) {
		return;
	}
	QDockWidget *dock = studio_ ? dockWidget(kStudioDockId) : nullptr;
	std::vector<std::string> serverDocks;
	for (const auto &entry : server_) {
		if (dockWidget(serverDockObjectName(entry.first))) {
			serverDocks.push_back(serverDockObjectName(entry.first));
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
