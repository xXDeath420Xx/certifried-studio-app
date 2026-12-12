#include "check.hpp"
#include "docks/dock-rules.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

using cf::Navigation;
using json = nlohmann::json;

namespace {

const std::string kToken(64, 'a');

json dock(const std::string &id, const std::string &title, const std::string &url)
{
	return json{{"id", id}, {"title", title}, {"url", url}};
}

const char *kChat = "https://certifriedmultitool.com/stream/bot/dock/chat?key=sbk_AAAAAAAAAAAAAAAAAAAAAA";
const char *kActivity = "https://certifriedmultitool.com/stream/bot/dock/activity?key=sbk_AAAAAAAAAAAAAAAAAAAAAA";

std::string parse(const json &params, std::vector<cf::ServerDock> &out)
{
	return cf::parseDocksSet(params, out);
}

bool refused(const json &params)
{
	std::vector<cf::ServerDock> out{{"keep", "Keep", "x"}};
	const std::string why = parse(params, out);
	// A refusal never changes what the caller has.
	return !why.empty() && out.size() == 1 && out[0].id == "keep";
}

} // namespace

int main()
{
	// --- the Studio page's addresses (never "localhost"; the token only in /auth) ---
	// The token never goes into an address the dock navigates to (Chromium keeps visited addresses on disk:
	// History, Top Sites, ukm_db): the dock opens /auth without it, and a script fetches /auth?t= from that page.
	CHECK(cf::studioStartUrl(51234) == "http://127.0.0.1:51234/auth");
	CHECK(cf::studioStartUrl(0).empty());
	CHECK(cf::studioStartUrl(65536).empty());
	{
		const std::string s = cf::studioAuthScript(51234, kToken);
		CHECK(s.find("var o='http://127.0.0.1:51234'") != std::string::npos);
		// only in that page: the right origin (not an earlier engine's port) and /auth
		CHECK(s.find("location.origin!==o") != std::string::npos);
		CHECK(s.find("location.pathname!=='/auth'") != std::string::npos);
		CHECK(s.find("fetch(o+'/auth?t=" + kToken + "'") != std::string::npos); // absolute: never another port
		CHECK(s.find("redirect:'manual'") != std::string::npos);
		CHECK(s.find("location.replace(o+'/index.html')") != std::string::npos);
		CHECK(s.find("localhost") == std::string::npos);
	}
	CHECK(cf::studioAuthScript(1, "Ab_-0123456789xyz").find("auth?t=Ab_-0123456789xyz") != std::string::npos);
	CHECK(cf::studioAuthScript(0, kToken).empty());
	CHECK(cf::studioAuthScript(65536, kToken).empty());
	CHECK(cf::studioAuthScript(51234, "").empty());
	CHECK(cf::studioAuthScript(51234, "short").empty());
	CHECK(cf::studioAuthScript(51234, std::string(64, 'a') + "'+alert(1)+'")
		      .empty()); // never breaks out of the string
	CHECK(cf::studioAuthScript(51234, std::string(257, 'a')).empty());
	CHECK(cf::studioPageUrl(51234) == "http://127.0.0.1:51234/index.html");
	CHECK(cf::studioPageUrl(0).empty());
	CHECK(cf::studioOrigin(51234) == "http://127.0.0.1:51234");
	CHECK(cf::studioOrigin(70000).empty());

	// --- origins ---
	CHECK(cf::urlOrigin("http://127.0.0.1:51234/index.html") == "http://127.0.0.1:51234");
	CHECK(cf::urlOrigin("http://127.0.0.1:51234") == "http://127.0.0.1:51234");
	CHECK(cf::urlOrigin("HTTP://127.0.0.1:51234/auth?t=x") == "http://127.0.0.1:51234");
	CHECK(cf::urlOrigin("https://CertiFriedMultitool.com/stream/bot/dock/chat?key=x") ==
	      "https://certifriedmultitool.com");
	CHECK(cf::urlOrigin("https://certifriedmultitool.com:443/x") == "https://certifriedmultitool.com");
	CHECK(cf::urlOrigin("http://example.test:80/x") == "http://example.test");
	CHECK(cf::urlOrigin("https://example.test:8443/x") == "https://example.test:8443");
	CHECK(cf::urlOrigin("https://example.test?x=1") == "https://example.test");
	CHECK(cf::urlOrigin("https://example.test#x") == "https://example.test");
	CHECK(cf::urlOrigin("https://user:pw@example.test/").empty());
	CHECK(cf::urlOrigin("https://example.test\\@evil.test/").empty());
	CHECK(cf::urlOrigin("https://exa mple.test/").empty());
	CHECK(cf::urlOrigin("https://example.test/\x01").empty());
	CHECK(cf::urlOrigin("https://").empty());
	CHECK(cf::urlOrigin("https://:443/").empty());
	CHECK(cf::urlOrigin("https://example.test:/").empty());
	CHECK(cf::urlOrigin("https://example.test:99999/").empty());
	CHECK(cf::urlOrigin("https://example.test:12a/").empty());
	CHECK(cf::urlOrigin("ftp://example.test/").empty());
	CHECK(cf::urlOrigin("file:///C:/x").empty());
	CHECK(cf::urlOrigin("javascript:alert(1)").empty());
	CHECK(cf::urlOrigin("").empty());
	// 127.0.0.1 with another port is another origin
	CHECK(cf::urlOrigin("http://127.0.0.1:51235/") != cf::studioOrigin(51234));

	// --- where a dock page may go ---
	const std::string studio = cf::studioOrigin(51234);
	CHECK(cf::classifyNavigation(cf::studioStartUrl(51234), studio) == Navigation::Allowed);
	CHECK(cf::classifyNavigation("http://127.0.0.1:51234/index.html", studio) == Navigation::Allowed);
	CHECK(cf::classifyNavigation("http://127.0.0.1:51235/index.html", studio) == Navigation::External);
	CHECK(cf::classifyNavigation("http://localhost:51234/index.html", studio) == Navigation::External);
	CHECK(cf::classifyNavigation("https://certifriedmultitool.com/dashboard", studio) == Navigation::External);
	CHECK(cf::classifyNavigation("about:blank", studio) == Navigation::Blank);
	CHECK(cf::classifyNavigation("data:text/html;base64,PGh0bWw+", studio) == Navigation::LoadError);
	CHECK(cf::classifyNavigation("DATA:text/html,x", studio) == Navigation::LoadError);
	CHECK(cf::classifyNavigation("devtools://devtools/bundled/inspector.html", studio) == Navigation::Ignore);
	CHECK(cf::classifyNavigation("file:///C:/Windows/win.ini", studio) == Navigation::Blocked);
	CHECK(cf::classifyNavigation("javascript:alert(1)", studio) == Navigation::Blocked);
	CHECK(cf::classifyNavigation("ms-settings:privacy", studio) == Navigation::Blocked);
	CHECK(cf::classifyNavigation("https://user@example.test/", studio) == Navigation::Blocked);
	CHECK(cf::classifyNavigation("", studio) == Navigation::Blocked);
	// No allowed origin (an unknown page): nothing is "Allowed"
	CHECK(cf::classifyNavigation("http://127.0.0.1:51234/", "") == Navigation::External);
	// Server docks: their own site only
	const std::string server = cf::urlOrigin(kChat);
	CHECK(cf::classifyNavigation(kActivity, server) == Navigation::Allowed);
	CHECK(cf::classifyNavigation("https://www.twitch.tv/x", server) == Navigation::External);

	// --- links the Studio page may open in the browser (Electron Studio's rule) ---
	CHECK(cf::studioMayOpenExternally("https://certifriedmultitool.com/dashboard"));
	CHECK(cf::studioMayOpenExternally("https://www.certifriedmultitool.com/x?y=1"));
	CHECK(cf::studioMayOpenExternally("HTTPS://CertiFriedMultitool.com/"));
	CHECK(!cf::studioMayOpenExternally("http://certifriedmultitool.com/"));
	CHECK(!cf::studioMayOpenExternally("https://certifriedmultitool.com:8443/"));
	CHECK(!cf::studioMayOpenExternally("https://evilcertifriedmultitool.com/"));
	CHECK(!cf::studioMayOpenExternally("https://certifriedmultitool.com.evil.test/"));
	CHECK(!cf::studioMayOpenExternally("https://example.test/"));
	CHECK(!cf::studioMayOpenExternally("https://u@certifriedmultitool.com/"));
	CHECK(!cf::studioMayOpenExternally("file:///C:/x"));

	// --- page titles (CEF shows the URL while a page has no title) ---
	CHECK(cf::isPageTitle("CertiFried Studio"));
	CHECK(cf::isPageTitle("Chat"));
	CHECK(!cf::isPageTitle(""));
	CHECK(!cf::isPageTitle("   "));
	CHECK(!cf::isPageTitle("127.0.0.1:51234/auth?t=" + kToken));
	CHECK(!cf::isPageTitle("http://127.0.0.1:51234/index.html"));
	CHECK(!cf::isPageTitle("about:blank"));
	CHECK(!cf::isPageTitle("data:text/html;base64,PGh0bWw+"));

	// --- docks.set ---
	std::vector<cf::ServerDock> docks;
	CHECK(parse(json{{"docks", json::array({dock("chat", "CertiFried Chat", kChat),
						dock("activity", "CertiFried Activity", kActivity)})}},
		    docks)
		      .empty());
	CHECK(docks.size() == 2);
	CHECK(docks[0].id == "chat" && docks[0].title == "CertiFried Chat" && docks[0].url == kChat);
	CHECK(docks[1].id == "activity");
	CHECK(parse(json{{"docks", json::array()}}, docks).empty());
	CHECK(docks.empty());
	// http is allowed for a self-hosted CertiFried (Studio's own check decides which server it trusts)
	CHECK(parse(json{{"docks",
			  json::array({dock("chat", "Chat", "http://192.168.1.5:3000/stream/bot/dock/chat?key=x")})}},
		    docks)
		      .empty());
	CHECK(cf::serverDockObjectName("chat") == "certifried-chat");

	CHECK(refused(json()));
	CHECK(refused(json::array()));
	CHECK(refused(json{{"docks", nullptr}}));
	CHECK(refused(json{{"docks", "x"}}));
	CHECK(refused(json{{"docks", json::array({1})}}));
	CHECK(refused(json{{"docks", json::array({dock("Chat", "Chat", kChat)})}}));  // upper case id
	CHECK(refused(json{{"docks", json::array({dock("-chat", "Chat", kChat)})}})); // leading '-'
	CHECK(refused(json{{"docks", json::array({dock("", "Chat", kChat)})}}));      // empty id
	CHECK(refused(json{{"docks", json::array({dock(std::string(33, 'a'), "Chat", kChat)})}}));
	CHECK(refused(json{{"docks", json::array({dock("studio", "Studio", kChat)})}})); // would be certifried-studio
	CHECK(refused(json{{"docks", json::array({dock("chat", "Chat", kChat), dock("chat", "Chat 2", kChat)})}}));
	CHECK(refused(json{{"docks", json::array({dock("chat", "", kChat)})}}));
	CHECK(refused(json{{"docks", json::array({dock("chat", std::string(81, 'x'), kChat)})}}));
	CHECK(refused(json{{"docks", json::array({dock("chat", "Ch\nat", kChat)})}}));
	CHECK(refused(json{{"docks", json::array({json{{"id", "chat"}, {"title", 5}, {"url", kChat}}})}}));
	CHECK(refused(json{{"docks", json::array({json{{"id", "chat"}, {"title", "Chat"}}})}}));
	CHECK(refused(
		json{{"docks", json::array({dock("chat", "Chat", "https://certifriedmultitool.com/dashboard")})}}));
	CHECK(refused(json{{"docks", json::array({dock("chat", "Chat", "file:///C:/stream/bot/dock/chat")})}}));
	CHECK(refused(json{{"docks", json::array({dock("chat", "Chat", "javascript:'/stream/bot/dock/'")})}}));
	CHECK(refused(json{{"docks", json::array({dock("chat", "Chat", "https://u@x.test/stream/bot/dock/chat")})}}));
	CHECK(refused(json{{"docks", json::array({dock("chat", "Chat", std::string(kChat) + " x")})}}));
	CHECK(refused(
		json{{"docks", json::array({dock("chat", "Chat", std::string(kChat) + std::string(2100, 'x'))})}}));
	{
		json many = json::array();
		for (int i = 0; i < 9; i++) {
			many.push_back(dock("d" + std::to_string(i), "D", kChat));
		}
		CHECK(refused(json{{"docks", many}}));
	}

	// --- what is remembered between runs: ids and titles, never URLs ---
	cf::DockMemory mem;
	mem.studioPlaced = true;
	mem.serverDocks = {{"chat", "CertiFried Chat", kChat}, {"activity", "CertiFried Activity", kActivity}};
	const std::string text = cf::dockMemoryText(mem);
	CHECK(text.find("sbk_") == std::string::npos);
	CHECK(text.find("http") == std::string::npos);
	const cf::DockMemory back = cf::parseDockMemory(text);
	CHECK(back.studioPlaced);
	CHECK(back.serverDocks.size() == 2);
	CHECK(back.serverDocks[0].id == "chat" && back.serverDocks[0].title == "CertiFried Chat");
	CHECK(back.serverDocks[0].url.empty());
	CHECK(!cf::parseDockMemory("").studioPlaced);
	CHECK(cf::parseDockMemory("not json").serverDocks.empty());
	CHECK(cf::parseDockMemory("[]").serverDocks.empty());
	CHECK(cf::parseDockMemory(R"({"studioPlaced":"yes","serverDocks":{}})").serverDocks.empty());
	CHECK(!cf::parseDockMemory(R"({"studioPlaced":"yes"})").studioPlaced);
	// Bad entries are skipped, good ones kept; duplicates once
	const cf::DockMemory mixed = cf::parseDockMemory(
		R"({"studioPlaced":true,"serverDocks":[{"id":"chat","title":"Chat"},{"id":"BAD","title":"x"},)"
		R"({"id":"studio","title":"x"},{"id":"chat","title":"again"},{"id":"controls"},5,)"
		R"({"id":"activity","title":"Activity","url":"https://x.test/stream/bot/dock/activity?key=k"}]})");
	CHECK(mixed.studioPlaced);
	CHECK(mixed.serverDocks.size() == 2);
	CHECK(mixed.serverDocks[0].id == "chat" && mixed.serverDocks[0].title == "Chat");
	CHECK(mixed.serverDocks[1].id == "activity" && mixed.serverDocks[1].url.empty());

	// --- the smoke probe ---
	const std::string probe = cf::smokeProbeScript();
	CHECK(probe.find("window.studio.call('state:get')") != std::string::npos);
	CHECK(probe.find(cf::kSmokeProbePrefix) != std::string::npos);
	CHECK(cf::parseSmokeProbeTitle(std::string(cf::kSmokeProbePrefix) + R"({"ok":true,"state":true})") ==
	      (json{{"ok", true}, {"state", true}}));
	CHECK(cf::parseSmokeProbeTitle("CertiFried Studio").is_discarded());
	CHECK(cf::parseSmokeProbeTitle(std::string(cf::kSmokeProbePrefix) + "{bad").is_discarded());
	CHECK(cf::parseSmokeProbeTitle(std::string(cf::kSmokeProbePrefix) + "[1]").is_discarded());

	return CHECK_RESULT();
}
