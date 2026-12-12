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
//   Server docks     docks.set {docks:[{id, title, url}]}: CertiFried's chat, activity and controls dock pages
//                    (Studio's obs-docks.js addresses, /stream/bot/dock/...), as docks "certifried-<id>". Their URLs
//                    hold the dock key: never logged, never remembered (Studio keeps them, encrypted).

#include <nlohmann/json.hpp>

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
	std::string url;   // http(s), a /stream/bot/dock/ page (empty in what is remembered)
};

inline constexpr std::size_t kMaxServerDocks = 8;

// docks.set params. "" and the docks on success; else the reason (answered as error 'bad_params'; nothing changes).
// Never throws.
std::string parseDocksSet(const nlohmann::json &params, std::vector<ServerDock> &out);

// "certifried-<id>"
std::string serverDockObjectName(const std::string &id);

// What the bridge keeps in plugin_config/certifried-bridge/docks.json: whether the Studio dock was given its first
// place, and the server docks' ids and titles, so that they exist (with a waiting text) before OBS restores the dock
// layout at the next start. URLs are never written.
struct DockMemory {
	bool studioPlaced = false;
	std::vector<ServerDock> serverDocks; // url always empty
};

std::string dockMemoryText(const DockMemory &memory);
// Anything unreadable gives an empty memory; never throws.
DockMemory parseDockMemory(const std::string &text);

// Smoke test only (CF_SMOKE=1): a script run in the Studio dock that calls window.studio.call('state:get') and
// reports {ok, state} through the page title, as "cf-smoke-probe:<json>", then puts the old title back.
inline constexpr const char *kSmokeProbePrefix = "cf-smoke-probe:";
std::string smokeProbeScript();
// The JSON after the prefix, or a discarded value when `title` is not a probe answer.
nlohmann::json parseSmokeProbeTitle(const std::string &title);

} // namespace cf
