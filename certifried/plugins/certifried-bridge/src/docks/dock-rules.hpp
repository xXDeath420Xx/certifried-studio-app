#pragma once

// Pure rules for the bridge's docks (Task 2.7): the Studio dock's page addresses, where a dock page may go, the
// docks.set message, what the bridge remembers about the server docks between runs, and the smoke test's probe. No
// libobs, no Qt widgets: unit tested in tests/dock-rules-test.cpp.
//
//   Studio dock      id "certifried-studio", title "CertiFried Studio". Shows studio-engine's page, which only ever
//                    lives at http://127.0.0.1:<port>/ (the port changes with every engine start). Each engine.ready
//                    opens /auth in the same widget and fetches /auth?t=<token> from it (studioAuthScript): /auth
//                    sets the session cookie, then the page goes to /index.html. The token is never logged, never
//                    remembered and never in a visited address.
//   Server docks     docks.set {docks:[{id, title, url}], notice}: CertiFried's chat, activity and controls dock
//                    pages (Studio's obs-docks.js addresses, /stream/bot/dock/...), as docks "certifried-<id>". Their
//                    URLs hold the dock key: never logged, never remembered by the bridge (Studio keeps them,
//                    encrypted). A dock without an address is not set up yet. The bridge also finds the CertiFried
//                    docks among the app's own custom browser docks (takeCertiFriedDocks) so Studio can keep their key.
//   Other rules      external launches (RateGate), the start script's budget (StartAttempts), retries, the page guard
//                    against pop-ups and middle clicks, and the server's "denied" page.

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace cf {

inline constexpr const char *kStudioDockId = "certifried-studio";
inline constexpr const char *kStudioDockTitle = "CertiFried Studio";

// The token is never in an address the dock navigates to: Chromium keeps visited addresses on disk (History, Top
// Sites, ukm_db; found by the smoke test). The dock opens studioStartUrl (/auth without a token: a plain 403 page of
// Studio's own site), then runs studioAuthScript in it: a fetch of /auth?t=<token> (studio-engine sets the session
// cookie cf_t_<port> on its 302), then location.replace to /index.html.
std::string studioStartUrl(int port); // http://127.0.0.1:<port>/auth; "" for a bad port
// "" when the port is not 1-65535 or the token has not the engine's shape. Holds the token: never log it. It acts only
// in the page http://127.0.0.1:<port>/auth, so it never sends the token to an earlier engine's port.
std::string studioAuthScript(int port, const std::string &token);
// http://127.0.0.1:<port>/index.html (for a page that already has its session cookie); "" for a bad port.
std::string studioPageUrl(int port);
// http://127.0.0.1:<port>; "" for a bad port.
std::string studioOrigin(int port);

// "scheme://host[:port]" in lower case for an http or https URL (the default port, 80 or 443, is left out), else "".
// A URL with user info ('@' before the host), a backslash, whitespace or a control character gives "".
std::string urlOrigin(const std::string &url);

enum class Navigation {
	Allowed,   // the dock's own site (same origin)
	Blank,     // about:blank (the bridge clears a page with it)
	LoadError, // obs-browser's error page (a data: URL): the page did not load
	External,  // another http or https site: opened in the person's browser, the dock goes back to its page
	Ignore,    // DevTools (Inspect) reports its own navigations through the same widget
	Blocked,   // anything else (file:, javascript:, ...): the dock goes back to its page
};

// What a dock does when its page starts loading `url`. `allowedOrigin` is urlOrigin() of the dock's own page.
Navigation classifyNavigation(const std::string &url, const std::string &allowedOrigin);

// The links the Studio page may hand to the person's browser when it tries to open them in itself: https on
// certifriedmultitool.com or a subdomain, as Electron Studio's own window allows (main.js openExternal). Anything else
// is only refused.
bool studioMayOpenExternally(const std::string &url);

// True when `title` is a page's own title, not what CEF shows while a page has none (its URL) and not empty.
bool isPageTitle(const std::string &title);

struct ServerDock {
	std::string id;    // [a-z0-9][a-z0-9-]{0,31}, unique, never "studio"
	std::string title; // 1-80 characters, no control characters
	std::string url;   // http(s), a /stream/bot/dock/ page; "" = not set up yet (and always in what is remembered)
};

inline constexpr std::size_t kMaxServerDocks = 8;

// docks.set params {docks:[{id, title, url}], notice?}. A dock whose url is "" exists but is not set up yet: Studio
// has no dock key, and the dock offers "Set up CertiFried docks" (an explicit new key). `notice` (optional text) is
// shown in such docks, e.g. why the last try failed: cut to 200 Unicode code points (Studio's cap too), control
// characters made spaces; never a reason to refuse. "" and the docks on success; else the reason (answered as error
// 'bad_params'; nothing changes). Never throws.
std::string parseDocksSet(const nlohmann::json &params, std::vector<ServerDock> &out, std::string *notice = nullptr);

// The dock key in a dock address: the value of its `key` query parameter when it is "sbk_" + [A-Za-z0-9_-]{1,64};
// else "". (The smoke test's hashes of the secrets this run.)
std::string dockKeyOf(const std::string &url);

// The app's own user.ini [BasicWindow] ExtraBrowserDocks (OBS custom browser docks, imported from OBS with the rest of
// its settings): the CertiFried dock pages among them, for Studio to keep their dock key (docks.imported). A
// CertiFried dock page is an http(s) address whose path is exactly /stream/bot/dock/activity, /controls or /chat and
// which has a dock key (dockKeyOf); id = the page kind. In the list's order, with their titles. Nothing is removed
// here. Never throws.
struct ImportedDocks {
	std::vector<ServerDock> docks;
};
ImportedDocks takeCertiFriedDocks(const std::string &extraBrowserDocks);

// docks.importDone {docks:[{title, url}]}: the entries Studio took (at most 32). "" on success, else the reason.
std::string parseImportDone(const nlohmann::json &params, std::vector<std::pair<std::string, std::string>> &taken);

// ExtraBrowserDocks without exactly the given (title, url) entries; every other entry as it was. With nothing removed
// (or not a JSON array), remaining is the text unchanged. Never throws.
struct RemovedDocks {
	int removed = 0;
	std::string remaining;
};
RemovedDocks removeExactDocks(const std::string &extraBrowserDocks,
			      const std::vector<std::pair<std::string, std::string>> &entries);

// SHA-256 (lower-case hex) of an ExtraBrowserDocks entry's title and address, as remembered in docks.json until that
// entry is gone (the address holds the dock key: never written as such). Length-prefixed, so the join is unambiguous.
std::string dockEntryHash(const std::string &title, const std::string &url);
// ExtraBrowserDocks without the entries whose dockEntryHash is listed; as removeExactDocks otherwise.
RemovedDocks removeHashedDocks(const std::string &extraBrowserDocks, const std::vector<std::string> &hashes);

// "certifried-<id>"
std::string serverDockObjectName(const std::string &id);

// Task 2.14: the object name OBS gives a custom browser dock, its title + "_extraBrowser" (frontend/widgets/
// OBSBasic_Browser.cpp AddExtraBrowserDock, OBJ_NAME_SUFFIX in frontend/utility/ExtraBrowsersModel.hpp). OBS saves the
// dock layout (user.ini DockState, QMainWindow::saveState) by object name. "" for an empty title, one with a control
// character, or one longer than 200 code points.
std::string customDockObjectName(const std::string &title);

// What the bridge keeps in plugin_config/certifried-bridge/docks.json: whether the Studio dock was given its first
// place, and the server docks' ids and titles, so that they exist (with a waiting text) before OBS restores the dock
// layout at the next start. URLs are never written.
struct DockInherit {
	std::string id;         // the server dock that replaces it
	std::string objectName; // customDockObjectName of the custom dock Studio took (docks.importDone)
};

struct DockMemory {
	bool studioPlaced = false;
	bool ukmCleaned = false;
	// dockEntryHash of the user.ini entries Studio took (docks.importDone), until they are removed: at the clean exit,
	// or at the next start before OBS loads its custom docks (after a crash)
	std::vector<std::string>
		removeFromUserIni; // obs-browser's shared segmentation_platform/ukm_db was deleted once (earlier betas)
	std::vector<ServerDock> serverDocks; // url always empty
	// Task 2.14: the custom docks a server dock replaces (at most 16; titles only, never an address), and the server
	// docks whose place is settled (they took a replaced dock's place, were placed by default, or had none to take).
	std::vector<DockInherit> inherit;
	std::vector<std::string> placed;
};

// The saved places a server dock may take, in order: the custom docks it replaces (memory.inherit) and the custom dock
// named like it (`title` + "_extraBrowser": Electron Studio's "Set up OBS" made custom docks with Studio's own titles,
// and installs that took them before Task 2.14 kept no inherit entry). No duplicates, never the dock's own name.
std::vector<std::string> inheritCandidates(const DockMemory &memory, const std::string &id, const std::string &title);
// Remembers that server dock `id` replaces the custom dock `title` (no-op for a bad id or title, a known pair, or a
// full list).
void rememberInherit(DockMemory &memory, const std::string &id, const std::string &title);
// The custom docks Studio took for server dock `id` (memory.inherit's object names). Only these count as "the custom
// dock it replaces is still there": a custom dock the person made with the same title is never waited for.
std::vector<std::string> takenCustomDocks(const DockMemory &memory, const std::string &id);
// The dock's place is settled: in `placed`, and its inherit entries are dropped.
void markPlaced(DockMemory &memory, const std::string &id);
bool isPlaced(const DockMemory &memory, const std::string &id);

// Places settled in this session (`pending`, at most 16 valid ids) reach docks.json only at the clean exit, after OBS
// saved the dock layout that holds them (commitPlaced): when the session that took a place crashes, the next start takes
// it again (its inherit entries are kept until then).
void notePlaced(std::vector<std::string> &pending, const std::string &id);
bool isSettled(const DockMemory &memory, const std::vector<std::string> &pending, const std::string &id);
// markPlaced for each pending id, then `pending` is empty.
void commitPlaced(DockMemory &memory, std::vector<std::string> &pending);

// Task 4.1 fix round 1: the first-run wizard replaced user.ini (and its DockState) with OBS Studio's, which has none of
// the CertiFried docks: forget where they were placed, so the next start places them as on a first start (the Studio dock
// floating over the main window, the server docks docked on the right). The inherit list is kept.
void forgetDockPlaces(DockMemory &memory);

std::string dockMemoryText(const DockMemory &memory);
// Anything unreadable gives an empty memory; never throws.
DockMemory parseDockMemory(const std::string &text);

// At most one external browser launch per `gap` from the CertiFried docks; the rest are dropped.
class RateGate {
public:
	explicit RateGate(std::chrono::milliseconds gap) : gap_(gap) {}
	bool allow(std::chrono::steady_clock::time_point now);

private:
	std::chrono::milliseconds gap_;
	bool any_ = false;
	std::chrono::steady_clock::time_point last_{};
};

// The Studio dock's start script runs every 250 ms while its page waits. Runs while the dock is hidden or tabbed
// away are not counted (obs-browser has no browser for a widget never shown): tick() is true once `limit` shown runs
// have passed without the page loading.
class StartAttempts {
public:
	explicit StartAttempts(int limit) : limit_(limit) {}
	bool tick(bool visible);
	void reset() { runs_ = 0; }
	int runs() const { return runs_; }

private:
	int limit_;
	int runs_ = 0;
};

// A failed dock page is tried again after 5, 10, 20, 40, then 60 s (attempt 0, 1, ...), while its dock is shown.
int retryDelayMs(int attempt);

// Run in every page a dock shows (as obs-browser's startup script at each load end, and while a page starts loading):
// window.open, new-window and middle clicks on links. obs-browser itself hands a pop-up's or a middle-clicked link's
// address to QDesktopServices::openUrl whatever its scheme (file:, ms-settings:, ...) and has no hook for it, so the
// page cancels them and asks the bridge through its title instead: "cf-open:<address>". The bridge applies the dock's
// own rule (Studio: studioMayOpenExternally), the 2 s gate and shell.open.
inline constexpr const char *kOpenRequestPrefix = "cf-open:";
std::string pageGuardScript();
// The address of an open request title when it is an http(s) address (urlOrigin) of at most 2048 characters, else "".
std::string parseOpenRequest(const std::string &title);

// The server's "denied" dock page (401: "This dock key was replaced or removed"; dashboard stream-bot/dock.ejs) has the
// title kDockDeniedTitle, as its error page does. deniedProbeScript tells them apart from the page text and answers
// through the title: "cf-dock-state:denied".
inline constexpr const char *kDockDeniedTitle = "CertiFried · CertiFried";
inline constexpr const char *kDockStatePrefix = "cf-dock-state:";
std::string deniedProbeScript();

// Smoke test only (CF_SMOKE=1): a script run in the Studio dock that calls window.studio.call('state:get') and
// reports {ok, state, voice:{mic, level}|null, pcmFrames} through the page title, as "cf-smoke-probe:<json>", then
// puts the old title back (voice: Studio's microphone state and last level, for the mic tap's smoke check, Task 2.9;
// pcmFrames: the engine's own count of PCM frames it received, state.smoke.pcmFrames, null when the engine has none,
// Task 2.10b). startHelper (Task 2.10b, B.6): first window.studio.call('gamepad:settings', {enabled: true}), which
// makes the engine start its input helper (the job check); then helper: true/false says whether that call was ok.
// Nothing in the script comes from a request.
inline constexpr const char *kSmokeProbePrefix = "cf-smoke-probe:";
std::string smokeProbeScript(bool startHelper = false);
// The JSON after the prefix, or a discarded value when `title` is not a probe answer.
nlohmann::json parseSmokeProbeTitle(const std::string &title);

// ---- Closing while browser docks load (Task 4.4a, browser-settle.hpp)
//
// obs-browser makes a browser dock's browser in a task it queues on CEF's thread the first time the widget shows
// (QCefWidgetInternal::Init, which then gives the widget its window container). The task holds a raw pointer to the
// widget, and the widget's destructor only closes a browser that exists. So a widget deleted before its task ran leaves
// a task that later makes a browser for freed memory under a destroyed window: CEF's check fails and the app crashes at
// its close (the owner's PC, Task 4.4). Before browser widgets go, a barrier task is queued on CEF's thread behind those
// tasks, in rounds: a round is done when no widget queued its task after the round's barrier was posted, that is when
// the widgets that have queued it (their ids; the window container is how a widget shows it) after the barrier ran are
// among those that had before it was posted. Otherwise another round.
inline constexpr int kMaxSettleRounds = 8;
bool settleRoundDone(const std::set<std::uintptr_t> &queuedBefore, const std::set<std::uintptr_t> &queuedAfter);

} // namespace cf
