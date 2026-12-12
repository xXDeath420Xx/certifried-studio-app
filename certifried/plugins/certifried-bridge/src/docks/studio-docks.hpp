#pragma once

// The bridge's docks (Task 2.7), in OBS's own browser (obs-browser's QCef panels). Rules: dock-rules.hpp.
//
//   Studio dock "certifried-studio" ("CertiFried Studio")
//     - Created at obs_module_post_load, before OBS restores the dock layout, so it is saved and restored like any
//       dock. Until its page has loaded, and whenever studio-engine is not running, it shows a plain status text
//       ("Studio is starting…", "Studio is importing your settings…", "Studio is restarting…"), never a browser
//       error page.
//     - Each engine.ready opens http://127.0.0.1:<port>/auth?t=<token> in the same widget (one QCefWidget for the
//       app's whole run, with its own cookie store "certifried_studio_dock", so the session cookie cf_t_<port> lives
//       apart from every other dock). The dock is never created again.
//     - The page may only show its own site (http://127.0.0.1:<port>). When it opens anything else in itself, the
//       dock goes back to Studio's page; a CertiFried https link (Electron Studio's rule, studioMayOpenExternally)
//       goes to the person's browser through the bridge's shell.open. Pop-ups (window.open, target=_blank) go to the
//       browser through obs-browser itself; Studio's page has none.
//     - The first time the app runs with it, the dock is shown as a floating window over the main window. From then
//       on the person's dock layout decides.
//   Server docks "certifried-<id>" (docks.set): CertiFried's chat, activity and controls pages, kept on their own
//     site; a web link they open in themselves goes to the person's browser. Created or updated by
//     docks.set, removed when Studio no longer lists them. Their ids and titles (not the URLs, which hold the dock
//     key) are remembered in docks.json so they exist at the next start before the layout is restored; until Studio
//     sends their addresses they show a waiting text.
//
// The token and dock URLs are never logged and never written anywhere. obs-browser's CEF log level is FATAL
// (obs-browser-plugin.cpp), so CEF does not log them either. Qt thread only.

#include "docks/dock-rules.hpp"
#include "engine/supervisor.hpp"

#include <QPointer>
#include <QString>
#include <QWidget>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class QLabel;
class QTimer;
class QDockWidget;
class QCefWidget;
struct QCef;
struct QCefCookieManager;

namespace cf {

// What the smoke test's vendor reads from its own thread (smoke-vendor.hpp). Written on the Qt thread.
struct DockSmokeState {
	std::mutex mutex;
	bool studioDock = false; // the dock exists
	bool visible = false;
	bool loaded = false;                  // Studio's page has loaded (its own title arrived)
	std::string pageTitle;                // the page's own title (never a URL)
	std::string status;                   // the waiting text shown, or "" while the page shows
	int probeRuns = 0;                    // probes started
	nlohmann::json probe;                 // the last probe answer, or null
	int urlEvents = 0;                    // the Studio dock's page: navigations seen
	int titleEvents = 0;                  // the Studio dock's page: titles seen
	bool browser = false;                 // the Studio dock's browser widget exists
	std::vector<std::string> serverDocks; // object names of the server docks that exist
	std::vector<std::string> trayLabels;  // the "CertiFried Studio" submenu's items (written by plugin-main)
	std::string trayPlace;                // "tray", "tools" or "" (no submenu yet)
};

// One dock's widget: a status text until its page has loaded, then the page.
class DockPage : public QWidget {
	Q_OBJECT

public:
	using OpenExternal = std::function<void(const std::string &url)>;

	// `name` is the dock's id, for the log (never its address).
	DockPage(const std::string &name, const QString &waitingText, OpenExternal openExternal,
		 QWidget *parent = nullptr);
	~DockPage() override;

	// Shows `text` and keeps the page hidden (it is not closed).
	void showStatus(const QString &text);
	// Opens `url` (in the same widget, made at the first call). The page shows once it has its own title.
	// `allowedOrigin` is the only site the page may show; a page that goes elsewhere is sent back to `homeUrl`.
	// `startScript` (the Studio dock's studioAuthScript; holds the token) is run in the page every 250 ms until the
	// page has its own title; it acts only in the page it is meant for. Such a page that has no title of its own in
	// time counts as not loaded.
	void open(QCef *cef, QCefCookieManager *cookies, const std::string &url, const std::string &allowedOrigin,
		  const std::string &homeUrl, const std::string &startScript = std::string());
	void runScript(const std::string &script);

	bool loaded() const { return loaded_; }
	// For the smoke test's diagnostics: events seen from the page since the app started.
	int urlEvents() const { return urlEvents_; }
	int titleEvents() const { return titleEvents_; }
	bool hasBrowser() const { return browser_ != nullptr; }
	const QString &pageTitle() const { return pageTitle_; }
	const QString &statusText() const { return statusText_; }

signals:
	void changed();                       // loaded, title or status changed
	void titleSeen(const QString &title); // every title the page sets (the smoke probe answers through it)

private slots:
	// Connected by name (SIGNAL/SLOT), so the connection uses the widget's own meta-object from obs-browser.
	void onUrl(const QString &url);
	void onTitle(const QString &title);

private:
	void reveal();
	void loadFailed();
	void retryLater();
	bool makeBrowser();
	void checkStarted();

	QLabel *label_ = nullptr;
	QCefWidget *browser_ = nullptr;
	QTimer *retry_ = nullptr;
	QTimer *fallback_ = nullptr;
	QTimer *stall_ = nullptr; // the page has not started loading: its browser may need making again
	QTimer *start_ = nullptr; // runs startScript_
	std::string startScript_; // may hold the token: never logged
	int startRuns_ = 0;
	QCef *cef_ = nullptr;
	QCefCookieManager *cookies_ = nullptr;
	int remakes_ = 0;
	OpenExternal openExternal_;
	std::string name_;
	QString waitingText_;
	QString statusText_;
	QString pageTitle_;
	std::string url_; // the last address opened (may hold a token or a dock key: never logged)
	std::string allowedOrigin_;
	std::string homeUrl_;
	bool awaiting_ = false; // opened, its page has not loaded yet
	bool started_ = false;  // since the last open(), the page started loading (its own site)
	bool failed_ = false;   // the last load failed (obs-browser's error page was replaced by about:blank)
	bool loaded_ = false;
	int retries_ = 0;
	bool loggedLoad_ = false;
	int urlEvents_ = 0;
	int titleEvents_ = 0;
};

class Docks {
public:
	struct Setup {
		std::filesystem::path memoryFile;      // plugin_config/certifried-bridge/docks.json
		bool studio = false;                   // this build has studio-engine
		DockPage::OpenExternal openExternal;   // a web link a dock page opened in itself
		std::shared_ptr<DockSmokeState> smoke; // CF_SMOKE=1 only, else null
	};

	// obs_module_post_load: the Studio dock and the remembered server docks.
	explicit Docks(Setup setup);
	~Docks();
	Docks(const Docks &) = delete;
	Docks &operator=(const Docks &) = delete;

	// OBS_FRONTEND_EVENT_FINISHED_LOADING: the first time, the Studio dock is shown (floating, over the main window).
	void finishedLoading();
	void engineStatus(const EngineStatus &status);
	// engine.ready: opens /auth?t=<token> on the new port in the Studio dock. Never log the token.
	void engineReady(int port, const std::string &token);
	// docks.set (already checked by parseDocksSet).
	void setServerDocks(const std::vector<ServerDock> &docks);
	// window.show: the main window (out of the tray, not minimised) and the Studio dock, raised.
	void showStudio();
	// Smoke test: runs the state:get probe in the Studio dock (its answer arrives through the page title).
	void runSmokeProbe();
	// OBS_FRONTEND_EVENT_EXIT: the docks are removed (their browsers closed while CEF still runs), then the cookie
	// stores and the QCef object are freed.
	void close();

private:
	struct ServerEntry {
		std::string title;
		std::string url;
		QPointer<DockPage> page;
	};

	void whenBrowserReady(std::function<void()> fn);
	QCefCookieManager *cookies(QCefCookieManager *&slot, const char *storage);
	DockPage *addDock(const std::string &id, const std::string &title, const QString &waiting,
			  DockPage::OpenExternal openExternal = nullptr);
	QDockWidget *dockWidget(const std::string &id) const;
	void saveMemory();
	void updateSmoke();

	Setup setup_;
	DockMemory memory_;
	QCef *cef_ = nullptr;
	QCefCookieManager *studioCookies_ = nullptr;
	QCefCookieManager *serverCookies_ = nullptr;
	std::vector<std::function<void()>> pending_; // waiting for CEF to start
	QPointer<QTimer> cefPoll_;
	QPointer<DockPage> studio_;
	std::map<std::string, ServerEntry> server_; // by id
	int studioPort_ = 0;
	bool closed_ = false;
};

} // namespace cf
