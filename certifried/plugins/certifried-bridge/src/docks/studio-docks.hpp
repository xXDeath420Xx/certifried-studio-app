#pragma once

// The bridge's docks (Task 2.7), in OBS's own browser (obs-browser's QCef panels). Rules: dock-rules.hpp.
//
//   Studio dock "certifried-studio" ("CertiFried Studio")
//     - Created at obs_module_post_load, before OBS restores the dock layout, so it is saved and restored like any
//       dock. Until its page has loaded, and whenever studio-engine is not running, it shows a plain status text
//       ("Studio is starting…", "Studio is importing your settings…", "Studio is restarting…"), never a browser
//       error page.
//     - Each engine.ready opens http://127.0.0.1:<port>/auth (no token) in the same widget and runs studioAuthScript
//       in it, which fetches /auth?t=<token>: the session cookie cf_t_<port> is set and the page goes to /index.html.
//       One QCefWidget for the app's whole run; the dock is never created again.
//     - Its browser storage is private and in memory only (an incognito CEF request context): nothing it visits or
//       stores reaches the disk. If that storage cannot be made, Studio is not opened at all (never in the shared
//       store); the next engine.ready tries again.
//     - The page may only show its own site (http://127.0.0.1:<port>). obs-browser offers no hook before a
//       navigation, so when the page has gone elsewhere the dock clears its session cookie and opens Studio again
//       through /auth. A CertiFried https link (Electron Studio's rule, studioMayOpenExternally) goes to the
//       person's browser through the bridge's shell.open. Pop-ups and middle clicks are blocked in the page
//       (pageGuardScript).
//     - The first time the app runs with it, the dock is shown as a floating window over the main window. From then
//       on the person's dock layout decides.
//   Server docks "certifried-<id>" (docks.set): CertiFried's chat, activity and controls pages, kept on their own
//     site; a web link they open in themselves goes to the person's browser. Private in-memory storage as well (their
//     addresses hold the dock key). Created or updated by docks.set, removed when Studio no longer lists them. Their
//     ids and titles (not the URLs) are remembered in docks.json so they exist at the next start before the layout
//     is restored; until Studio sends their addresses they show a waiting text. A dock with no address yet offers
//     "Set up CertiFried docks"; a page the server denies (its key was replaced) offers "Reconnect docks". Either is
//     the person's explicit request for a new dock key (Setup::reconnect).
//     Their place (Task 2.14, dock-place.hpp), once per dock, after OBS restored the layout: a server dock takes the
//     saved place of the custom browser dock it replaces (the ones Studio took, docks.importDone, or the custom dock
//     named like it), so the person's chat, activity and controls docks stay where they were, shown or hidden as they
//     were. While that custom dock still exists (the first start, before it is taken out) nothing changes. A dock that
//     is new and has no such place is docked on the right, in one tab group with the other CertiFried docks, and shown
//     (not in the smoke test: its pages must never open there). A remembered dock with no such place keeps its own.
//
// Hidden or tabbed-away docks wait: obs-browser makes a page's browser only once its widget is shown, so nothing is
// counted or retried until then, and a failed page is tried again as soon as its dock shows.
//
// The token and dock URLs are never logged and never written anywhere. obs-browser's CEF log level is FATAL
// (obs-browser-plugin.cpp), so CEF does not log them either. Qt thread only.

#include "docks/dock-rules.hpp"
#include "engine/supervisor.hpp"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <nlohmann/json.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

class QLabel;
class QPushButton;
class QTimer;
class QDockWidget;
class QCefWidget;
struct QCef;
struct QCefCookieManager;

namespace cf {

// What the smoke test's vendor reads from its own thread (smoke-vendor.hpp). Written on the Qt thread.
struct DockSmokeState {
	struct Server {
		std::string name; // object name
		bool loaded = false;
		bool denied = false;
	};

	std::mutex mutex;
	bool studioDock = false; // the dock exists
	bool visible = false;
	bool loaded = false;                 // Studio's page has loaded (its own title arrived)
	std::string pageTitle;               // the page's own title (never a URL)
	std::string status;                  // the waiting text shown, or "" while the page shows
	int probeRuns = 0;                   // probes started
	nlohmann::json probe;                // the last probe answer, or null
	int urlEvents = 0;                   // the Studio dock's page: navigations seen
	int titleEvents = 0;                 // the Studio dock's page: titles seen
	bool browser = false;                // the Studio dock's browser widget exists
	std::vector<Server> serverDocks;     // the server docks that exist
	std::vector<std::string> trayLabels; // the "CertiFried Studio" submenu's items (written by plugin-main)
	std::string trayPlace;               // "tray", "tools" or "" (no submenu yet)
	std::set<std::string> secretHashes;  // SHA-256 (hex) of every token and dock key seen this run
	int linksDelivered = 0;              // certifried-studio links handed to Studio (Task 2.8, plugin-main)
	nlohmann::json shortcut;             // the last read-shortcut reply ({id, result} or {id, error}), or null
	nlohmann::json launch;      // the last launch reply ({id, result} or {id, error}), or null (Task 2.10b)
	nlohmann::json job;         // the last job answer {pid, inJob: 1 | 0 | -1}, or null (Task 2.10b)
	nlohmann::json diagnostics; // the last diagnostics result {ok, file, error, entries}, or null (Task 3.4)
	int micFrames = 0;          // mic PCM frames the link took for studio-engine (Task 2.9, plugin-main)
	std::vector<std::pair<std::string, std::string>> micStates; // every mic.state sent: {state, reason}
	struct SoundEvent {
		std::string event; // sound.started, sound.ended or sound.error
		std::string id;
		std::string reason; // sound.error only
	};
	std::vector<SoundEvent> soundEvents; // every sound event sent (Task 2.10, plugin-main)
};

// One dock's widget: a status text (and at times an action button) until its page has loaded, then the page.
class DockPage : public QWidget {
	Q_OBJECT

public:
	using OpenExternal = std::function<void(const std::string &url)>;

	// `name` is the dock's id, for the log (never its address). `studioPage`: the Studio dock (its page guard).
	DockPage(const std::string &name, bool studioPage, const QString &waitingText, OpenExternal openExternal,
		 QWidget *parent = nullptr);
	~DockPage() override;

	// Shows `text` and keeps the page hidden (it is not closed).
	void showStatus(const QString &text);
	// A button under the status text (until the next open() or hideAction()).
	void showAction(const QString &text, std::function<void()> onClick);
	void hideAction();
	// Opens `url` (in the same widget, made at the first call). The page shows once it has its own title.
	// `allowedOrigin` is the only site the page may show; a page that goes elsewhere is sent back to `homeUrl`, or
	// handed to the leave handler when there is one. `startScript` (the Studio dock's studioAuthScript; holds the
	// token) is run in the page every 250 ms until the page has its own title; it acts only in the page it is meant
	// for. Such a page with no title of its own after kStartScriptRuns shown runs counts as not loaded.
	void open(QCef *cef, QCefCookieManager *cookies, const std::string &url, const std::string &allowedOrigin,
		  const std::string &homeUrl, const std::string &startScript = std::string());
	// Called instead of going back to homeUrl when the page left its own site (the Studio dock: new session).
	void setLeaveHandler(std::function<void()> onLeave) { onLeave_ = std::move(onLeave); }
	void runScript(const std::string &script);

	// Task 4.4a: the app closes. Its timers stop, it never makes or remakes a browser again, and its browser widgets
	// (also replaced ones) are hidden explicitly (fix round 1, review I1): a browser widget shown for the first time
	// during the close (a dock layout change while docks are removed) would queue its making on CEF's thread after the
	// close's barrier (browser-settle.hpp). An explicitly hidden widget is never shown by its parent again.
	void freeze();
	// obs-browser has queued the task that makes this page's browser (its window container exists); the widget shows.
	bool browserQueued() const;

	bool loaded() const { return loaded_; }
	bool denied() const { return denied_; }
	const QString &pageTitle() const { return pageTitle_; }
	const QString &statusText() const { return statusText_; }
	// For the smoke test's diagnostics: events seen from the page since the app started.
	int urlEvents() const { return urlEvents_; }
	int titleEvents() const { return titleEvents_; }
	bool hasBrowser() const { return browser_ != nullptr; }

signals:
	void changed();                       // loaded, title or status changed
	void titleSeen(const QString &title); // every title the page sets (the smoke probe answers through it)
	void deniedPage();                    // the server's "dock key replaced or removed" page

protected:
	void showEvent(QShowEvent *event) override;

private slots:
	// Connected by name (SIGNAL/SLOT), so the connection uses the widget's own meta-object from obs-browser.
	void onUrl(const QString &url);
	void onTitle(const QString &title);

private:
	void reveal();
	void loadFailed();
	void retryLater();
	void retryNow();
	bool makeBrowser();
	void checkStarted();
	void leave();
	void requestOpen(const std::string &url);

	QLabel *label_ = nullptr;
	QPushButton *action_ = nullptr;
	std::function<void()> onAction_;
	std::function<void()> onLeave_;
	QCefWidget *browser_ = nullptr;
	std::vector<QPointer<QCefWidget>> retired_; // replaced browser widgets, deleted after a barrier (checkStarted)
	QTimer *retry_ = nullptr;
	QTimer *fallback_ = nullptr;
	QTimer *stall_ = nullptr; // the page has not started loading: its browser may need making again
	QTimer *start_ = nullptr; // runs startScript_
	QTimer *guard_ = nullptr; // runs pageGuardScript while a page starts loading
	int guardRuns_ = 0;
	QCef *cef_ = nullptr;
	QCefCookieManager *cookies_ = nullptr;
	OpenExternal openExternal_;
	RateGate gate_{std::chrono::milliseconds(2000)}; // this dock's external launches: one per 2 s, the rest dropped
	std::string name_;
	bool studioPage_ = false;
	QString waitingText_;
	QString statusText_;
	QString pageTitle_;
	std::string url_; // the last address opened (may hold a dock key: never logged)
	std::string allowedOrigin_;
	std::string homeUrl_;
	std::string startScript_; // may hold the token: never logged
	StartAttempts attempts_;
	bool awaiting_ = false;       // opened, its page has not loaded yet
	bool started_ = false;        // since the last open(), the page started loading (its own site)
	bool failed_ = false;         // the last load failed (obs-browser's error page was replaced by about:blank)
	bool retryWhenShown_ = false; // a retry came due while the dock was hidden
	bool loaded_ = false;
	bool denied_ = false;
	int retries_ = 0;
	int remakes_ = 0;
	bool loggedLoad_ = false;
	bool frozen_ = false;
	int urlEvents_ = 0;
	int titleEvents_ = 0;
};

class Docks {
public:
	struct Setup {
		std::filesystem::path memoryFile;    // plugin_config/certifried-bridge/docks.json
		std::filesystem::path obsBrowserDir; // plugin_config/obs-browser (CEF's root cache folder)
		bool studio = false;                 // this build has studio-engine
		DockPage::OpenExternal openExternal; // a web link a dock page opened (after that dock's own 2 s gate)
		std::function<void()> reconnect;     // the person asked for a new dock key (a button in a server dock)
		std::shared_ptr<DockSmokeState> smoke; // CF_SMOKE=1 only, else null
	};

	// obs_module_post_load: the Studio dock and the remembered server docks. Also clears what earlier betas left in
	// the docks' old on-disk stores (and, once, obs-browser's shared ukm_db) while CEF is not running yet.
	explicit Docks(Setup setup);
	~Docks();
	Docks(const Docks &) = delete;
	Docks &operator=(const Docks &) = delete;

	// OBS_FRONTEND_EVENT_FINISHED_LOADING: the first time, the Studio dock is shown (floating, over the main window);
	// the remembered server docks take the places of the custom docks they replace (Task 2.14).
	void finishedLoading();
	void engineStatus(const EngineStatus &status);
	// engine.ready: opens Studio's page on the new port in the Studio dock. Never log the token.
	void engineReady(int port, const std::string &token);
	// docks.set (already checked by parseDocksSet).
	void setServerDocks(const std::vector<ServerDock> &docks, const std::string &notice);
	// window.show: the main window (out of the tray, not minimised) and the Studio dock, raised.
	void showStudio();
	// Smoke test: runs the state:get probe in the Studio dock (its answer arrives through the page title); startHelper:
	// first turns Studio's controller input on, so the engine starts its input helper (dock-rules.hpp).
	void runSmokeProbe(bool startHelper = false);
	// Smoke test: shows the server dock `id` (so its page loads).
	void showServerDock(const std::string &id);
	// CI's first-run wizard test only (CF_SMOKE_WIZARD=accept-all, Task 4.4a fix round 1): once CEF runs (started here
	// if needed), docks two test docks on the right in one tab group, "certifried-smoke-slow" in front and
	// "certifried-smoke-tab" behind it; once the layout has settled, keeps CEF's thread busy for busyMs
	// (postCefBarrier) and opens `url` (a local page that never answers) in both, in a private in-memory store, so
	// their browsers' making is queued behind the busy task and the close begins while it still is.
	// `then(busy, docks, tabbed)` runs afterwards on the Qt thread. False (then is never called) when it cannot start.
	bool openSmokeDocks(const std::string &url, std::uint32_t busyMs,
			    std::function<void(bool busy, int docks, bool tabbed)> then);
	// What docks.json remembers.
	DockMemory &memory() { return memory_; }
	void saveMemory();
	// Task 2.14: OBS_FRONTEND_EVENT_EXIT, after OBS saved its dock layout (and the caller wrote user.ini): the places
	// settled in this session are written to docks.json. Before that they are kept in memory only.
	bool hasUnsavedPlaces() const { return !placedNow_.empty(); }
	void savePlaces();
	// OBS_FRONTEND_EVENT_EXIT: no page makes a browser any more, every browser widget's queued task that makes its
	// browser runs first (browser-settle.hpp, at most kCloseSettle; Task 4.4a), then the docks are removed (their
	// browsers closed while CEF still runs), then the cookie stores and the QCef object are freed.
	void close();

private:
	struct ServerEntry {
		std::string title;
		std::string url;
		QPointer<DockPage> page;
	};

	void whenBrowserReady(std::function<void()> fn);
	QCefCookieManager *cookies(QCefCookieManager *&slot, const char *storage);
	DockPage *addDock(const std::string &id, bool studioPage, const std::string &title, const QString &waiting,
			  DockPage::OpenExternal openExternal = nullptr);
	QDockWidget *dockWidget(const std::string &id) const;
	void openStudio();
	// Task 2.14: every server dock whose place is not settled yet; `fresh`: ids made by this docks.set that docks.json
	// did not list (they get the default place when there is no saved one).
	void placeServerDocks(const std::set<std::string> &fresh);
	void showNotSetUp(ServerEntry &entry);
	void showDenied(ServerEntry &entry);
	void askReconnect();
	void cleanOldStores();
	void addSecret(const std::string &secret);
	void updateSmoke();

	Setup setup_;
	std::unique_ptr<QObject> context_; // parent of the Docks' timers: deleting it cancels them
	DockMemory memory_;
	std::vector<std::string> placedNow_; // places settled in this session, saved at the clean exit (savePlaces)
	QCef *cef_ = nullptr;
	QCefCookieManager *studioCookies_ = nullptr;
	QCefCookieManager *serverCookies_ = nullptr;
	std::vector<std::function<void()>> pending_; // waiting for CEF to start
	QPointer<QTimer> cefPoll_;
	QPointer<DockPage> studio_;
	std::vector<QPointer<DockPage>> smoke_;  // openSmokeDocks (CI only), front tab first
	std::shared_ptr<std::atomic<bool>> smokeBusy_; // its busy task ran
	std::map<std::string, ServerEntry> server_; // by id
	std::string notice_;
	bool reconnecting_ = false; // a reconnect was asked for; the buttons wait for Studio's answer
	int studioPort_ = 0;
	std::string studioToken_; // the running engine's token (memory only; for a new session after the page left)
	bool closed_ = false;
	bool loaded_ = false; // OBS_FRONTEND_EVENT_FINISHED_LOADING came: OBS has restored its dock layout
};

} // namespace cf
