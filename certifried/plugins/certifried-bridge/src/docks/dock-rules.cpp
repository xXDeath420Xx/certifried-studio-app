#include "docks/dock-rules.hpp"

#include "docks/page-guard.hpp" // generated from src/docks/page-guard.js
#include "engine/engine-config.hpp"

#include <QByteArray>
#include <QCryptographicHash>

#include <algorithm>
#include <cctype>
#include <set>

namespace cf {

namespace {

using json = nlohmann::json;

constexpr std::size_t kMaxUrl = 2048;
constexpr std::size_t kMaxTitleChars = 80;
constexpr const char *kDockPath = "/stream/bot/dock/"; // Studio's obs-docks.js DOCK_PATH

std::string lower(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
	return s;
}

bool startsWith(const std::string &s, const char *prefix)
{
	return s.rfind(prefix, 0) == 0;
}

bool validPort(int port)
{
	return port >= 1 && port <= 65535;
}

bool isControl(unsigned char c)
{
	return c < 0x20 || c == 0x7f;
}

// [a-z0-9][a-z0-9-]{0,31}, and never "studio" (its object name would be the Studio dock's).
bool validDockId(const std::string &id)
{
	if (id.empty() || id.size() > 32 || id == "studio") {
		return false;
	}
	for (std::size_t i = 0; i < id.size(); i++) {
		const char c = id[i];
		const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c == '-' && i > 0);
		if (!ok) {
			return false;
		}
	}
	return true;
}

// 1-80 characters (UTF-8 code points), no control characters.
bool validTitle(const std::string &title)
{
	std::size_t chars = 0;
	for (unsigned char c : title) {
		if (isControl(c)) {
			return false;
		}
		if ((c & 0xC0) != 0x80) {
			chars++;
		}
	}
	return chars >= 1 && chars <= kMaxTitleChars;
}

// An http(s) URL of a dock page: a good origin, and /stream/bot/dock/ in its path (before any query or fragment).
bool validDockUrl(const std::string &url)
{
	if (url.size() > kMaxUrl || urlOrigin(url).empty()) {
		return false;
	}
	const std::size_t authority = url.find("://") + 3;
	const std::size_t pathStart = url.find('/', authority);
	if (pathStart == std::string::npos) {
		return false;
	}
	const std::size_t pathEnd = url.find_first_of("?#", pathStart);
	const std::string path =
		url.substr(pathStart, pathEnd == std::string::npos ? std::string::npos : pathEnd - pathStart);
	return path.find(kDockPath) != std::string::npos;
}

const std::string *stringField(const json &object, const char *key)
{
	const auto it = object.find(key);
	return it != object.end() && it->is_string() ? &it->get_ref<const std::string &>() : nullptr;
}

} // namespace

std::string studioStartUrl(int port)
{
	return validPort(port) ? "http://127.0.0.1:" + std::to_string(port) + "/auth" : std::string();
}

std::string studioAuthScript(int port, const std::string &token)
{
	// tokenShapeOk: [A-Za-z0-9_-] only, so the token can never end the JavaScript string it sits in.
	if (!validPort(port) || !tokenShapeOk(token)) {
		return std::string();
	}
	return "(function(){var o='" + studioOrigin(port) +
	       "';if(location.origin!==o||location.pathname!=='/auth'||window.__cfAuth)return;window.__cfAuth=1;"
	       "fetch(o+'/auth?t=" +
	       token +
	       "',{redirect:'manual',credentials:'include',cache:'no-store'})"
	       ".then(function(){location.replace(o+'/index.html');},function(){window.__cfAuth=0;});})();";
}

std::string studioPageUrl(int port)
{
	return validPort(port) ? "http://127.0.0.1:" + std::to_string(port) + "/index.html" : std::string();
}

std::string studioOrigin(int port)
{
	return validPort(port) ? "http://127.0.0.1:" + std::to_string(port) : std::string();
}

std::string urlOrigin(const std::string &url)
{
	for (unsigned char c : url) {
		if (c <= 0x20 || c == 0x7f || c == '\\') {
			return std::string();
		}
	}
	const std::string low = lower(url);
	std::string scheme;
	if (startsWith(low, "http://")) {
		scheme = "http";
	} else if (startsWith(low, "https://")) {
		scheme = "https";
	} else {
		return std::string();
	}
	const std::size_t start = scheme.size() + 3;
	const std::size_t end = low.find_first_of("/?#", start);
	const std::string authority = low.substr(start, end == std::string::npos ? std::string::npos : end - start);
	if (authority.empty() || authority.find('@') != std::string::npos) {
		return std::string();
	}

	std::string host = authority;
	std::string port;
	const std::size_t colon = authority.rfind(':');
	if (colon != std::string::npos) {
		host = authority.substr(0, colon);
		port = authority.substr(colon + 1);
		if (port.empty() || port.size() > 5 ||
		    !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; })) {
			return std::string();
		}
		const int n = std::stoi(port);
		if (!validPort(n)) {
			return std::string();
		}
		port = std::to_string(n);
		if ((scheme == "http" && n == 80) || (scheme == "https" && n == 443)) {
			port.clear();
		}
	}
	if (host.empty()) {
		return std::string();
	}
	for (char c : host) {
		const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
		if (!ok) {
			return std::string();
		}
	}
	return scheme + "://" + host + (port.empty() ? std::string() : ":" + port);
}

Navigation classifyNavigation(const std::string &url, const std::string &allowedOrigin)
{
	const std::string low = lower(url);
	if (low == "about:blank") {
		return Navigation::Blank;
	}
	if (startsWith(low, "data:")) {
		return Navigation::LoadError;
	}
	if (startsWith(low, "devtools:") || startsWith(low, "chrome-devtools:")) {
		return Navigation::Ignore;
	}
	const std::string origin = urlOrigin(url);
	if (origin.empty()) {
		return Navigation::Blocked;
	}
	return !allowedOrigin.empty() && origin == allowedOrigin ? Navigation::Allowed : Navigation::External;
}

bool studioMayOpenExternally(const std::string &url)
{
	const std::string origin = urlOrigin(url);
	if (!startsWith(origin, "https://")) {
		return false;
	}
	const std::string host = origin.substr(8); // no port: https on 443 only
	const std::string site = "certifriedmultitool.com";
	return host == site || (host.size() > site.size() + 1 &&
				host.compare(host.size() - site.size() - 1, std::string::npos, "." + site) == 0);
}

bool isPageTitle(const std::string &title)
{
	const auto first = title.find_first_not_of(" \t");
	if (first == std::string::npos) {
		return false;
	}
	const auto last = title.find_last_not_of(" \t");
	const std::string trimmed = title.substr(first, last - first + 1);
	// CEF shows the address (perhaps without "http://") while a page has no title of its own: one word holding ':'
	// or '/'.
	const bool oneWord = trimmed.find_first_of(" \t") == std::string::npos;
	return !(oneWord && trimmed.find_first_of(":/") != std::string::npos);
}

std::string parseDocksSet(const json &params, std::vector<ServerDock> &out, std::string *notice)
{
	if (!params.is_object()) {
		return "docks.set needs {docks:[...]}";
	}
	const auto list = params.find("docks");
	if (list == params.end() || !list->is_array()) {
		return "docks.set needs {docks:[...]}";
	}
	if (list->size() > kMaxServerDocks) {
		return "too many docks";
	}
	std::vector<ServerDock> docks;
	std::set<std::string> ids;
	for (const json &entry : *list) {
		if (!entry.is_object()) {
			return "a dock is not an object";
		}
		const std::string *id = stringField(entry, "id");
		const std::string *title = stringField(entry, "title");
		const std::string *url = stringField(entry, "url");
		if (!id || !validDockId(*id)) {
			return "a dock id is not [a-z0-9-]";
		}
		if (!ids.insert(*id).second) {
			return "a dock id is used twice";
		}
		if (!title || !validTitle(*title)) {
			return "a dock title is empty, too long or has control characters";
		}
		if (!url || (!url->empty() && !validDockUrl(*url))) {
			return "a dock address is not a CertiFried dock page";
		}
		docks.push_back({*id, *title, *url});
	}
	std::string text;
	const auto n = params.find("notice");
	if (n != params.end() && !n->is_null()) {
		if (!n->is_string()) {
			return "notice is not text";
		}
		const std::string raw = n->get<std::string>();
		std::size_t points = 0;
		for (char ch : raw) {
			const unsigned char c = (unsigned char)ch;
			if ((c & 0xC0) != 0x80 && ++points > 200) {
				break; // cut before the 201st code point, never inside one
			}
			text += isControl(c) ? ' ' : ch;
		}
	}
	out = std::move(docks);
	if (notice) {
		*notice = std::move(text);
	}
	return std::string();
}

std::string dockKeyOf(const std::string &url)
{
	const std::size_t q = url.find('?');
	if (q == std::string::npos) {
		return std::string();
	}
	const std::size_t end = url.find('#', q);
	const std::string query = url.substr(q + 1, end == std::string::npos ? std::string::npos : end - q - 1);
	std::size_t pos = 0;
	while (pos <= query.size()) {
		const std::size_t amp = query.find('&', pos);
		const std::string part = query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
		if (part.rfind("key=", 0) == 0) {
			const std::string value = part.substr(4);
			if (value.size() < 5 || value.size() > 68 || value.rfind("sbk_", 0) != 0) {
				return std::string();
			}
			for (char c : value) {
				if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
				      c == '_' || c == '-')) {
					return std::string();
				}
			}
			return value;
		}
		if (amp == std::string::npos) {
			break;
		}
		pos = amp + 1;
	}
	return std::string();
}

ImportedDocks takeCertiFriedDocks(const std::string &extraBrowserDocks)
{
	ImportedDocks out;
	const json list = json::parse(extraBrowserDocks, nullptr, false);
	if (!list.is_array()) {
		return out;
	}
	for (const json &entry : list) {
		const std::string *url = entry.is_object() ? stringField(entry, "url") : nullptr;
		if (!url || urlOrigin(*url).empty() || dockKeyOf(*url).empty()) {
			continue;
		}
		const std::size_t authority = url->find("://") + 3;
		const std::size_t pathStart = url->find('/', authority);
		if (pathStart == std::string::npos) {
			continue;
		}
		const std::size_t pathEnd = url->find_first_of("?#", pathStart);
		const std::string path =
			url->substr(pathStart, pathEnd == std::string::npos ? std::string::npos : pathEnd - pathStart);
		for (const char *kind : {"activity", "controls", "chat"}) {
			if (path == std::string(kDockPath) + kind) {
				const std::string *title = stringField(entry, "title");
				out.docks.push_back({kind, title ? *title : std::string(), *url});
			}
		}
	}
	return out;
}

std::string parseImportDone(const json &params, std::vector<std::pair<std::string, std::string>> &taken)
{
	const auto list = params.is_object() ? params.find("docks") : params.end();
	if (!params.is_object() || list == params.end() || !list->is_array() || list->size() > 32) {
		return "docks.importDone needs {docks:[{title, url}]}";
	}
	std::vector<std::pair<std::string, std::string>> out;
	for (const json &entry : *list) {
		const std::string *title = entry.is_object() ? stringField(entry, "title") : nullptr;
		const std::string *url = entry.is_object() ? stringField(entry, "url") : nullptr;
		if (!title || !url) {
			return "a taken dock needs a title and an address";
		}
		out.emplace_back(*title, *url);
	}
	taken = std::move(out);
	return std::string();
}

RemovedDocks removeExactDocks(const std::string &extraBrowserDocks,
			      const std::vector<std::pair<std::string, std::string>> &entries)
{
	RemovedDocks out;
	out.remaining = extraBrowserDocks;
	const json list = json::parse(extraBrowserDocks, nullptr, false);
	if (!list.is_array() || entries.empty()) {
		return out;
	}
	json kept = json::array();
	for (const json &entry : list) {
		const std::string *title = entry.is_object() ? stringField(entry, "title") : nullptr;
		const std::string *url = entry.is_object() ? stringField(entry, "url") : nullptr;
		const bool match = title && url && std::any_of(entries.begin(), entries.end(), [&](const auto &e) {
					   return e.first == *title && e.second == *url;
				   });
		if (match) {
			out.removed++;
		} else {
			kept.push_back(entry);
		}
	}
	if (out.removed) {
		out.remaining = kept.dump();
	}
	return out;
}

std::string dockEntryHash(const std::string &title, const std::string &url)
{
	const std::string text = std::to_string(title.size()) + ":" + title + url;
	return QCryptographicHash::hash(QByteArray::fromStdString(text), QCryptographicHash::Sha256)
		.toHex()
		.toStdString();
}

RemovedDocks removeHashedDocks(const std::string &extraBrowserDocks, const std::vector<std::string> &hashes)
{
	RemovedDocks out;
	out.remaining = extraBrowserDocks;
	const json list = json::parse(extraBrowserDocks, nullptr, false);
	if (!list.is_array() || hashes.empty()) {
		return out;
	}
	json kept = json::array();
	for (const json &entry : list) {
		const std::string *title = entry.is_object() ? stringField(entry, "title") : nullptr;
		const std::string *url = entry.is_object() ? stringField(entry, "url") : nullptr;
		if (title && url &&
		    std::find(hashes.begin(), hashes.end(), dockEntryHash(*title, *url)) != hashes.end()) {
			out.removed++;
		} else {
			kept.push_back(entry);
		}
	}
	if (out.removed) {
		out.remaining = kept.dump();
	}
	return out;
}

std::string serverDockObjectName(const std::string &id)
{
	return "certifried-" + id;
}

namespace {
constexpr std::size_t kMaxInherit = 16;
constexpr std::size_t kMaxPlaced = 16;
constexpr std::size_t kMaxCustomTitleChars = 200;
constexpr const char *kCustomDockSuffix = "_extraBrowser"; // OBS's OBJ_NAME_SUFFIX

// customDockObjectName's shape, for names read back from docks.json.
bool validCustomObjectName(const std::string &name)
{
	const std::string suffix = kCustomDockSuffix;
	return name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0 &&
	       customDockObjectName(name.substr(0, name.size() - suffix.size())) == name;
}
} // namespace

std::string customDockObjectName(const std::string &title)
{
	std::size_t chars = 0;
	for (unsigned char c : title) {
		if (isControl(c)) {
			return std::string();
		}
		if ((c & 0xC0) != 0x80) {
			chars++;
		}
	}
	if (chars < 1 || chars > kMaxCustomTitleChars) {
		return std::string();
	}
	return title + kCustomDockSuffix;
}

std::vector<std::string> inheritCandidates(const DockMemory &memory, const std::string &id, const std::string &title)
{
	std::vector<std::string> out;
	const auto add = [&](const std::string &name) {
		if (!name.empty() && name != serverDockObjectName(id) &&
		    std::find(out.begin(), out.end(), name) == out.end()) {
			out.push_back(name);
		}
	};
	for (const DockInherit &i : memory.inherit) {
		if (i.id == id) {
			add(i.objectName);
		}
	}
	add(customDockObjectName(title));
	return out;
}

void rememberInherit(DockMemory &memory, const std::string &id, const std::string &title)
{
	const std::string name = customDockObjectName(title);
	if (!validDockId(id) || name.empty() || memory.inherit.size() >= kMaxInherit) {
		return;
	}
	for (const DockInherit &i : memory.inherit) {
		if (i.id == id && i.objectName == name) {
			return;
		}
	}
	memory.inherit.push_back({id, name});
}

void markPlaced(DockMemory &memory, const std::string &id)
{
	memory.inherit.erase(std::remove_if(memory.inherit.begin(), memory.inherit.end(),
					    [&](const DockInherit &i) { return i.id == id; }),
			     memory.inherit.end());
	if (validDockId(id) && !isPlaced(memory, id) && memory.placed.size() < kMaxPlaced) {
		memory.placed.push_back(id);
	}
}

bool isPlaced(const DockMemory &memory, const std::string &id)
{
	return std::find(memory.placed.begin(), memory.placed.end(), id) != memory.placed.end();
}

std::vector<std::string> takenCustomDocks(const DockMemory &memory, const std::string &id)
{
	std::vector<std::string> out;
	for (const DockInherit &i : memory.inherit) {
		if (i.id == id && std::find(out.begin(), out.end(), i.objectName) == out.end()) {
			out.push_back(i.objectName);
		}
	}
	return out;
}

void notePlaced(std::vector<std::string> &pending, const std::string &id)
{
	if (validDockId(id) && std::find(pending.begin(), pending.end(), id) == pending.end() &&
	    pending.size() < kMaxPlaced) {
		pending.push_back(id);
	}
}

bool isSettled(const DockMemory &memory, const std::vector<std::string> &pending, const std::string &id)
{
	return isPlaced(memory, id) || std::find(pending.begin(), pending.end(), id) != pending.end();
}

void forgetDockPlaces(DockMemory &memory)
{
	memory.studioPlaced = false;
	memory.serverDocks.clear();
	memory.placed.clear();
}

void commitPlaced(DockMemory &memory, std::vector<std::string> &pending)
{
	for (const std::string &id : pending) {
		markPlaced(memory, id);
	}
	pending.clear();
}

std::string dockMemoryText(const DockMemory &memory)
{
	json docks = json::array();
	for (const ServerDock &d : memory.serverDocks) {
		docks.push_back(json{{"id", d.id}, {"title", d.title}}); // never the URL (it holds the dock key)
	}
	json inherit = json::array();
	for (const DockInherit &i : memory.inherit) {
		inherit.push_back(json{{"id", i.id}, {"objectName", i.objectName}});
	}
	return json{{"version", 1},
		    {"studioPlaced", memory.studioPlaced},
		    {"ukmCleaned", memory.ukmCleaned},
		    {"removeFromUserIni", memory.removeFromUserIni},
		    {"serverDocks", docks},
		    {"inherit", inherit},
		    {"placed", memory.placed}}
		       .dump(2) +
	       "\n";
}

DockMemory parseDockMemory(const std::string &text)
{
	DockMemory memory;
	const json j = json::parse(text, nullptr, false);
	if (!j.is_object()) {
		return memory;
	}
	const auto flag = [&j](const char *key) {
		const auto it = j.find(key);
		return it != j.end() && it->is_boolean() && it->get<bool>();
	};
	memory.studioPlaced = flag("studioPlaced");
	memory.ukmCleaned = flag("ukmCleaned");
	const auto pending = j.find("removeFromUserIni");
	if (pending != j.end() && pending->is_array()) {
		for (const json &h : *pending) {
			if (h.is_string() && h.get_ref<const std::string &>().size() == 64 &&
			    h.get_ref<const std::string &>().find_first_not_of("0123456789abcdef") ==
				    std::string::npos &&
			    memory.removeFromUserIni.size() < 32) {
				memory.removeFromUserIni.push_back(h.get<std::string>());
			}
		}
	}
	const auto inherit = j.find("inherit");
	if (inherit != j.end() && inherit->is_array()) {
		for (const json &entry : *inherit) {
			const std::string *id = entry.is_object() ? stringField(entry, "id") : nullptr;
			const std::string *name = entry.is_object() ? stringField(entry, "objectName") : nullptr;
			if (id && validDockId(*id) && name && validCustomObjectName(*name) &&
			    memory.inherit.size() < kMaxInherit) {
				memory.inherit.push_back({*id, *name});
			}
		}
	}
	const auto placed = j.find("placed");
	if (placed != j.end() && placed->is_array()) {
		for (const json &id : *placed) {
			if (id.is_string() && validDockId(id.get_ref<const std::string &>()) &&
			    !isPlaced(memory, id.get<std::string>()) && memory.placed.size() < kMaxPlaced) {
				memory.placed.push_back(id.get<std::string>());
			}
		}
	}
	const auto docks = j.find("serverDocks");
	if (docks == j.end() || !docks->is_array()) {
		return memory;
	}
	std::set<std::string> ids;
	for (const json &entry : *docks) {
		if (memory.serverDocks.size() >= kMaxServerDocks) {
			break;
		}
		if (!entry.is_object()) {
			continue;
		}
		const std::string *id = stringField(entry, "id");
		const std::string *title = stringField(entry, "title");
		if (!id || !validDockId(*id) || !title || !validTitle(*title) || !ids.insert(*id).second) {
			continue;
		}
		memory.serverDocks.push_back({*id, *title, std::string()});
	}
	return memory;
}

bool RateGate::allow(std::chrono::steady_clock::time_point now)
{
	if (any_ && now - last_ < gap_) {
		return false;
	}
	any_ = true;
	last_ = now;
	return true;
}

bool StartAttempts::tick(bool visible)
{
	if (!visible) {
		return false;
	}
	return ++runs_ > limit_;
}

int retryDelayMs(int attempt)
{
	return std::min(60000, 5000 << std::min(std::max(attempt, 0), 4));
}

std::string pageGuardScript()
{
	return kPageGuardJs; // src/docks/page-guard.js
}

std::string parseOpenRequest(const std::string &title)
{
	if (!startsWith(title, kOpenRequestPrefix)) {
		return std::string();
	}
	const std::string url = title.substr(std::char_traits<char>::length(kOpenRequestPrefix));
	return url.size() > kMaxUrl || urlOrigin(url).empty() ? std::string() : url;
}

std::string deniedProbeScript()
{
	return std::string("(function(){var s=document.querySelector('.dock-state');"
			   "if(s&&/replaced or removed/i.test(s.textContent||''))document.title='") +
	       kDockStatePrefix + "denied';})();";
}

std::string smokeProbeScript(bool startHelper)
{
	// Plain ES5 so it runs whatever the page is; never throws into the page.
	const std::string probe = "var probe=function(helper){window.studio.call('state:get').then(function(x){"
				  "var v=x&&x.state&&x.state.voice;var s=x&&x.state&&x.state.smoke;"
				  "var r={ok:!!(x&&x.ok===true),state:!!(x&&x.state&&typeof x.state==='object'),"
				  "voice:v?{mic:String(v.mic),level:Number(v.level)||0}:null,"
				  "pcmFrames:s&&typeof s==='object'?(Number(s.pcmFrames)||0):null};"
				  "if(helper!==undefined)r.helper=helper;done(r);},"
				  "function(e){done({ok:false,error:err(e)});});};";
	const std::string start = startHelper ? "window.studio.call('gamepad:settings',{enabled:true}).then("
						"function(x){probe(!!(x&&x.ok===true));},function(){probe(false);});"
					      : "probe();";
	return std::string("(function(){var p='") + kSmokeProbePrefix +
	       "';var old=document.title;"
	       "var done=function(r){document.title=p+JSON.stringify(r);setTimeout(function(){document.title=old;},50);};"
	       "var err=function(e){return String((e&&e.message)||e).slice(0,200);};"
	       "try{if(!window.studio||typeof window.studio.call!=='function'){done({ok:false,error:'no window.studio'});"
	       "return;}" +
	       probe + start + "}catch(e){done({ok:false,error:err(e)});}})();";
}

json parseSmokeProbeTitle(const std::string &title)
{
	if (!startsWith(title, kSmokeProbePrefix)) {
		return json(json::value_t::discarded);
	}
	json j = json::parse(title.substr(std::char_traits<char>::length(kSmokeProbePrefix)), nullptr, false);
	return j.is_object() ? j : json(json::value_t::discarded);
}

bool settleRoundDone(const std::set<std::uintptr_t> &queuedBefore, const std::set<std::uintptr_t> &queuedAfter)
{
	return std::includes(queuedBefore.begin(), queuedBefore.end(), queuedAfter.begin(), queuedAfter.end());
}

} // namespace cf
