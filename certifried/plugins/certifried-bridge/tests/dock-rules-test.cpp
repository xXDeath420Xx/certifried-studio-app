#include "check.hpp"
#include "docks/dock-rules.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <set>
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
	CHECK(probe.find("x.state.voice") != std::string::npos); // Task 2.9: the mic state and level come back too
	CHECK(probe.find("x.state.smoke") != std::string::npos); // Task 2.10b: the engine's own PCM frame count
	CHECK(probe.find("pcmFrames:") != std::string::npos);
	CHECK(probe.find("gamepad:settings") == std::string::npos); // only when asked to start the helper
	const std::string helperProbe = cf::smokeProbeScript(true);
	CHECK(helperProbe.find("window.studio.call('gamepad:settings',{enabled:true})") != std::string::npos);
	CHECK(helperProbe.find("window.studio.call('state:get')") != std::string::npos);
	CHECK(helperProbe.find("r.helper=helper") != std::string::npos);
	CHECK(cf::parseSmokeProbeTitle(std::string(cf::kSmokeProbePrefix) + R"({"ok":true,"state":true})") ==
	      (json{{"ok", true}, {"state", true}}));
	CHECK(cf::parseSmokeProbeTitle("CertiFried Studio").is_discarded());
	CHECK(cf::parseSmokeProbeTitle(std::string(cf::kSmokeProbePrefix) + "{bad").is_discarded());
	CHECK(cf::parseSmokeProbeTitle(std::string(cf::kSmokeProbePrefix) + "[1]").is_discarded());

	// --- fix round 1 ---
	// docks.set: a dock without an address is "not set up yet"; an optional notice
	{
		std::vector<cf::ServerDock> out;
		std::string notice = "old";
		CHECK(cf::parseDocksSet(json{{"docks", json::array({dock("chat", "CertiFried Chat", "")})}}, out,
					&notice)
			      .empty());
		CHECK(out.size() == 1 && out[0].url.empty());
		CHECK(notice.empty());
		CHECK(cf::parseDocksSet(json{{"docks", json::array()},
					     {"notice", "Connect Studio to CertiFried first."}},
					out, &notice)
			      .empty());
		CHECK(notice == "Connect Studio to CertiFried first.");
		CHECK(refused(json{{"docks", json::array()}, {"notice", 5}}));
		// fix round 2: a long notice is cut to 200 Unicode code points (Studio's cap too), control characters
		// become spaces; never refused for that
		std::string longText;
		for (int i = 0; i < 60; i++) {
			longText += "Ünï 🎉"; // 5 code points, 10 bytes
		}
		CHECK(cf::parseDocksSet(json{{"docks", json::array()}, {"notice", longText}}, out, &notice).empty());
		std::size_t points = 0;
		for (unsigned char c : notice) {
			points += (c & 0xC0) != 0x80;
		}
		CHECK(points == 200);
		CHECK(notice == longText.substr(0, notice.size()));
		CHECK(json::parse(json(notice).dump()).get<std::string>() == notice); // still valid UTF-8
		CHECK(cf::parseDocksSet(json{{"docks", json::array()}, {"notice", "a\nb\tc"}}, out, &notice).empty());
		CHECK(notice == "a b c");
	}

	// the dock key in an address (for the smoke test's hashes); nothing else counts
	CHECK(cf::dockKeyOf(kChat) == "sbk_AAAAAAAAAAAAAAAAAAAAAA");
	CHECK(cf::dockKeyOf("https://x.test/stream/bot/dock/chat?a=1&key=sbk_abc-_9&b=2") == "sbk_abc-_9");
	CHECK(cf::dockKeyOf("https://x.test/stream/bot/dock/chat?key=nope").empty());
	CHECK(cf::dockKeyOf("https://x.test/stream/bot/dock/chat?xkey=sbk_abc").empty());
	CHECK(cf::dockKeyOf("https://x.test/stream/bot/dock/chat?key=sbk_a%20b").empty());
	CHECK(cf::dockKeyOf("https://x.test/stream/bot/dock/chat#key=sbk_abc").empty());
	CHECK(cf::dockKeyOf("").empty());

	// the app's own user.ini ExtraBrowserDocks: the CertiFried dock pages (path exactly /stream/bot/dock/<kind>, with a
	// dock key), in that list's order, with their titles; nothing is removed here
	{
		const std::string ini =
			R"([{"title":"Twitch chat","url":"https://www.twitch.tv/popout/x/chat","uuid":"{1}"},)"
			R"({"title":"CertiFried Chat","url":"https://certifriedmultitool.com/stream/bot/dock/chat?key=sbk_K1","uuid":"{4}"},)"
			R"({"title":"CertiFried Activity","url":"https://certifriedmultitool.com/stream/bot/dock/activity?key=sbk_K1","uuid":"{2}"},)"
			R"({"title":"Mine","url":"https://my.site/page?next=/stream/bot/dock/chat&key=sbk_K1","uuid":"{5}"},)"
			R"({"title":"Old","url":"https://certifriedmultitool.com/stream/bot/dock/chat/extra?key=sbk_K1","uuid":"{6}"},)"
			R"({"title":"No key","url":"https://certifriedmultitool.com/stream/bot/dock/chat","uuid":"{7}"}])";
		const cf::ImportedDocks got = cf::takeCertiFriedDocks(ini);
		CHECK(got.docks.size() == 2);
		CHECK(got.docks[0].id == "chat" && got.docks[0].title == "CertiFried Chat");
		CHECK(got.docks[0].url == "https://certifriedmultitool.com/stream/bot/dock/chat?key=sbk_K1");
		CHECK(got.docks[1].id == "activity");
		CHECK(cf::takeCertiFriedDocks(R"([{"title":"A","url":"https://a.test/"}])").docks.empty());
		CHECK(cf::takeCertiFriedDocks("").docks.empty());
		CHECK(cf::takeCertiFriedDocks("not json").docks.empty());
		CHECK(cf::takeCertiFriedDocks(R"([{"title":"X","url":"file:///C:/stream/bot/dock/chat?key=sbk_K"}])")
			      .docks.empty());

		// only the entries Studio reports it took, matched exactly (title and address); everything else stays as it was
		const cf::RemovedDocks rm = cf::removeExactDocks(
			ini, {{"CertiFried Chat", "https://certifriedmultitool.com/stream/bot/dock/chat?key=sbk_K1"},
			      {"Renamed", "https://certifriedmultitool.com/stream/bot/dock/activity?key=sbk_K1"}});
		CHECK(rm.removed == 1);
		const json rest = json::parse(rm.remaining);
		CHECK(rest.size() == 5);
		CHECK(rest[0]["title"] == "Twitch chat" && rest[0]["uuid"] == "{1}");
		CHECK(rest[1]["title"] == "CertiFried Activity"); // its title differs from the reported one: kept
		CHECK(rest[2]["title"] == "Mine");                // the substring in its query: never ours
		CHECK(cf::removeExactDocks(ini, {}).removed == 0);
		CHECK(cf::removeExactDocks(ini, {}).remaining == ini);
		CHECK(cf::removeExactDocks("not json", {{"a", "b"}}).remaining == "not json");
	}

	// fix round 3: what is taken out of user.ini is remembered as hashes of (title, address) until it is gone, so a
	// crash before the clean exit still removes it at the next start; never the addresses themselves
	{
		const std::string a =
			cf::dockEntryHash("CertiFried Chat", "https://x.test/stream/bot/dock/chat?key=sbk_K");
		CHECK(a.size() == 64 && a.find_first_not_of("0123456789abcdef") == std::string::npos);
		CHECK(a == cf::dockEntryHash("CertiFried Chat", "https://x.test/stream/bot/dock/chat?key=sbk_K"));
		CHECK(a != cf::dockEntryHash("Chat", "https://x.test/stream/bot/dock/chat?key=sbk_K"));
		CHECK(a != cf::dockEntryHash("CertiFried Chat", "https://x.test/stream/bot/dock/chat?key=sbk_L"));
		CHECK(cf::dockEntryHash("a\nb", "c") != cf::dockEntryHash("a", "b\nc")); // no ambiguity at the join

		const std::string ini =
			R"([{"title":"Mine","url":"https://my.site/?next=/stream/bot/dock/chat","uuid":"{1}"},)"
			R"({"title":"CertiFried Chat","url":"https://x.test/stream/bot/dock/chat?key=sbk_K","uuid":"{2}"}])";
		const cf::RemovedDocks rm = cf::removeHashedDocks(ini, {a});
		CHECK(rm.removed == 1);
		CHECK(json::parse(rm.remaining).size() == 1 && json::parse(rm.remaining)[0]["title"] == "Mine");
		CHECK(cf::removeHashedDocks(ini, {}).remaining == ini);
		CHECK(cf::removeHashedDocks(ini, {std::string(64, '0')}).removed == 0);

		cf::DockMemory m;
		m.removeFromUserIni = {a};
		const std::string text = cf::dockMemoryText(m);
		CHECK(text.find("sbk_") == std::string::npos && text.find("http") == std::string::npos);
		const cf::DockMemory b = cf::parseDockMemory(text);
		CHECK(b.removeFromUserIni.size() == 1 && b.removeFromUserIni[0] == a);
		CHECK(cf::parseDockMemory(R"({"removeFromUserIni":["nothex",5,")" + a + R"("]})")
			      .removeFromUserIni.size() == 1);
	}

	// docks.importDone {docks:[{title, url}]}
	{
		std::vector<std::pair<std::string, std::string>> taken;
		CHECK(cf::parseImportDone(
			      json{{"docks", json::array({json{{"title", "T"}, {"url", "https://x.test/a"}}})}}, taken)
			      .empty());
		CHECK(taken.size() == 1 && taken[0].first == "T" && taken[0].second == "https://x.test/a");
		CHECK(!cf::parseImportDone(json{{"docks", "x"}}, taken).empty());
		CHECK(!cf::parseImportDone(json{{"docks", json::array({json{{"title", 1}, {"url", "u"}}})}}, taken)
			       .empty());
		CHECK(!cf::parseImportDone(json(), taken).empty());
		json many = json::array();
		for (int i = 0; i < 33; i++) {
			many.push_back(json{{"title", "T"}, {"url", "u"}});
		}
		CHECK(!cf::parseImportDone(json{{"docks", many}}, taken).empty());
	}

	// remembered between runs: the import was handed to Studio; the shared ukm_db was cleaned once
	{
		cf::DockMemory m;
		m.ukmCleaned = true;
		const cf::DockMemory b = cf::parseDockMemory(cf::dockMemoryText(m));
		CHECK(b.ukmCleaned && !b.studioPlaced);
		CHECK(!cf::parseDockMemory("{}").ukmCleaned);
	}

	// Task 2.14: the custom docks a server dock replaces, by OBS's object name for them (<title>_extraBrowser)
	{
		CHECK(cf::customDockObjectName("CertiFried Chat") == "CertiFried Chat_extraBrowser");
		CHECK(cf::customDockObjectName("").empty());
		CHECK(cf::customDockObjectName("bad\ttitle").empty());
		CHECK(cf::customDockObjectName(std::string(200, 'x')) == std::string(200, 'x') + "_extraBrowser");
		CHECK(cf::customDockObjectName(std::string(201, 'x')).empty());
		CHECK(cf::customDockObjectName("Ch\xc3\xa4t") == "Ch\xc3\xa4t_extraBrowser"); // code points, not bytes

		cf::DockMemory m;
		// no inherit entry (an install that took its docks before Task 2.14): the custom dock named like it
		CHECK(cf::inheritCandidates(m, "chat", "CertiFried Chat") ==
		      std::vector<std::string>{"CertiFried Chat_extraBrowser"});
		cf::rememberInherit(m, "chat", "My chat");
		cf::rememberInherit(m, "chat", "My chat"); // once
		cf::rememberInherit(m, "activity", "Feed");
		cf::rememberInherit(m, "Bad Id", "x");  // never
		cf::rememberInherit(m, "controls", ""); // never
		CHECK(m.inherit.size() == 2);
		CHECK((cf::inheritCandidates(m, "chat", "CertiFried Chat") ==
		       std::vector<std::string>{"My chat_extraBrowser", "CertiFried Chat_extraBrowser"}));
		CHECK(cf::inheritCandidates(m, "chat", "My chat") == std::vector<std::string>{"My chat_extraBrowser"});
		CHECK(cf::inheritCandidates(m, "activity", "Feed") == std::vector<std::string>{"Feed_extraBrowser"});
		CHECK(cf::inheritCandidates(m, "x", "").empty());

		// remembered (titles only), read back; anything malformed is dropped
		const cf::DockMemory b = cf::parseDockMemory(cf::dockMemoryText(m));
		CHECK(b.inherit.size() == 2 && b.inherit[0].id == "chat" &&
		      b.inherit[0].objectName == "My chat_extraBrowser");
		const cf::DockMemory bad = cf::parseDockMemory(
			R"({"inherit":[{"id":"chat","objectName":"no suffix"},{"id":"Bad","objectName":"A_extraBrowser"},)"
			R"({"id":"chat","objectName":"_extraBrowser"},{"id":"chat"},5,{"id":"chat","objectName":"Ok_extraBrowser"}],)"
			R"("placed":["chat","chat","Bad Id",3,"activity"]})");
		CHECK(bad.inherit.size() == 1 && bad.inherit[0].objectName == "Ok_extraBrowser");
		CHECK((bad.placed == std::vector<std::string>{"chat", "activity"}));

		// settled once: placed, and its inherit entries dropped
		CHECK(!cf::isPlaced(m, "chat"));
		cf::markPlaced(m, "chat");
		cf::markPlaced(m, "chat");
		CHECK(cf::isPlaced(m, "chat") && m.placed.size() == 1);
		CHECK(m.inherit.size() == 1 && m.inherit[0].id == "activity");
		const cf::DockMemory c = cf::parseDockMemory(cf::dockMemoryText(m));
		CHECK(cf::isPlaced(c, "chat") && !cf::isPlaced(c, "activity"));
		// bounded
		cf::DockMemory full;
		for (int i = 0; i < 40; i++) {
			cf::rememberInherit(full, "d" + std::to_string(i), "T" + std::to_string(i));
			cf::markPlaced(full, "p" + std::to_string(i));
		}
		CHECK(full.inherit.size() == 16 && full.placed.size() == 16);
		// docks.json never holds an address
		CHECK(cf::dockMemoryText(m).find("http") == std::string::npos);

		// the custom docks Studio took for a dock: memory.inherit only, never the same-title fallback
		cf::DockMemory t;
		CHECK(cf::takenCustomDocks(t, "chat").empty());
		cf::rememberInherit(t, "chat", "My chat");
		cf::rememberInherit(t, "activity", "Feed");
		CHECK(cf::takenCustomDocks(t, "chat") == std::vector<std::string>{"My chat_extraBrowser"});
		CHECK(cf::takenCustomDocks(t, "controls").empty());

		// Task 2.14 review: a place settled in this session stays out of docks.json until the clean exit commits it
		std::vector<std::string> pending;
		const std::string before = cf::dockMemoryText(t);
		cf::notePlaced(pending, "chat");
		cf::notePlaced(pending, "chat");
		cf::notePlaced(pending, "Bad Id");
		CHECK(pending == std::vector<std::string>{"chat"});
		CHECK(cf::isSettled(t, pending, "chat") && !cf::isPlaced(t, "chat"));
		CHECK(!cf::isSettled(t, pending, "activity"));
		CHECK(cf::dockMemoryText(t) == before); // a save during the session (crash after it) writes no mark
		CHECK(cf::takenCustomDocks(t, "chat").size() == 1); // kept: the next start can take the place again
		cf::commitPlaced(t, pending);
		CHECK(pending.empty());
		const cf::DockMemory saved = cf::parseDockMemory(cf::dockMemoryText(t));
		CHECK(cf::isPlaced(saved, "chat") && !cf::isPlaced(saved, "activity"));
		CHECK(cf::takenCustomDocks(saved, "chat").empty() &&
		      cf::takenCustomDocks(saved, "activity").size() == 1);
		std::vector<std::string> many;
		for (int i = 0; i < 40; i++) {
			cf::notePlaced(many, "p" + std::to_string(i));
		}
		CHECK(many.size() == 16);
	}

	// external browser launches from the docks: at most one per 2 s, the rest dropped
	{
		using clock = std::chrono::steady_clock;
		const clock::time_point t0{};
		cf::RateGate gate(std::chrono::milliseconds(2000));
		CHECK(gate.allow(t0));
		CHECK(!gate.allow(t0 + std::chrono::milliseconds(1999)));
		CHECK(gate.allow(t0 + std::chrono::milliseconds(2000)));
		CHECK(!gate.allow(t0 + std::chrono::milliseconds(2500)));
		CHECK(gate.allow(t0 + std::chrono::milliseconds(4100)));
	}

	// the Studio dock's start script: runs while the dock is hidden or tabbed away are not counted
	{
		cf::StartAttempts a(3);
		CHECK(!a.tick(false) && !a.tick(false) && !a.tick(false) && !a.tick(false));
		CHECK(a.runs() == 0);
		CHECK(!a.tick(true) && !a.tick(true) && !a.tick(true));
		CHECK(a.tick(true)); // the 4th shown run: used up
		a.reset();
		CHECK(a.runs() == 0 && !a.tick(true));
	}
	CHECK(cf::retryDelayMs(0) == 5000 && cf::retryDelayMs(1) == 10000 && cf::retryDelayMs(3) == 40000);
	CHECK(cf::retryDelayMs(4) == 60000 && cf::retryDelayMs(50) == 60000);

	// pop-ups and middle clicks: the page asks the bridge through its title ("cf-open:<address>"), which applies the
	// dock's own rule, the 2 s gate and shell.open; only http(s) addresses are ever taken
	{
		const std::string g = cf::pageGuardScript();
		CHECK(g.find("window.open") != std::string::npos && g.find("auxclick") != std::string::npos);
		CHECK(g.find("__cfGuard") != std::string::npos && g.find(cf::kOpenRequestPrefix) != std::string::npos);
		CHECK(cf::parseOpenRequest("cf-open:https://www.twitch.tv/x") == "https://www.twitch.tv/x");
		CHECK(cf::parseOpenRequest("cf-open:http://example.test/") == "http://example.test/");
		CHECK(cf::parseOpenRequest("cf-open:c:/windows/system32/calc.exe").empty());
		CHECK(cf::parseOpenRequest("cf-open:file:///C:/x").empty());
		CHECK(cf::parseOpenRequest("cf-open:ms-settings:privacy").empty());
		CHECK(cf::parseOpenRequest("cf-open:https://a b/").empty());
		CHECK(cf::parseOpenRequest("Chat · CertiFried").empty());
		// at most 2048 characters (as the guard)
		const std::string longUrl = "https://a.test/" + std::string(2048 - 15, 'x');
		CHECK(longUrl.size() == 2048);
		CHECK(cf::parseOpenRequest("cf-open:" + longUrl) == longUrl);
		CHECK(cf::parseOpenRequest("cf-open:" + longUrl + "y").empty());
		// the guard is page-guard.js, compiled in
		CHECK(g.find("var MAX = 2048;") != std::string::npos);
	}

	// Task 4.1 fix round 1: the first-run wizard copied OBS Studio's user.ini, whose dock layout (DockState) has none of
	// the CertiFried docks; the next start places them again as on a first start. The inherit list (custom docks the
	// server docks replace) and the user.ini entries still to remove are kept.
	{
		cf::DockMemory m;
		m.studioPlaced = true;
		m.ukmCleaned = true;
		m.serverDocks = {{"chat", "CertiFried Chat", ""}, {"activity", "CertiFried Activity", ""}};
		m.placed = {"chat", "activity"};
		m.removeFromUserIni = {"abc"};
		cf::rememberInherit(m, "controls", "CertiFried Controls");
		cf::forgetDockPlaces(m);
		CHECK(!m.studioPlaced);
		CHECK(m.serverDocks.empty() && m.placed.empty());
		CHECK(m.ukmCleaned && m.removeFromUserIni.size() == 1 && m.inherit.size() == 1);
		const cf::DockMemory back = cf::parseDockMemory(cf::dockMemoryText(m));
		CHECK(!back.studioPlaced && back.serverDocks.empty() && back.placed.empty() && back.inherit.size() == 1);
	}

	// a server dock page whose key was replaced or removed (the server's 401 "denied" page)
	CHECK(std::string(cf::kDockDeniedTitle) == "CertiFried · CertiFried");
	CHECK(cf::deniedProbeScript().find("replaced or removed") != std::string::npos);
	CHECK(cf::deniedProbeScript().find(cf::kDockStatePrefix) != std::string::npos);

	// Task 4.4a: closing while browser docks load. A barrier round is done only when no widget queued its browser task
	// after the barrier was posted (that task would run after the barrier, with the widget possibly gone).
	{
		const std::set<std::uintptr_t> none;
		const std::set<std::uintptr_t> ab = {0x10, 0x20};
		CHECK(cf::settleRoundDone(none, none));
		CHECK(cf::settleRoundDone(ab, ab));
		CHECK(cf::settleRoundDone(ab, {0x10}));     // one went meanwhile: nothing new queued
		CHECK(!cf::settleRoundDone(none, {0x30}));  // a dock shown just before the close queued its task
		CHECK(!cf::settleRoundDone(ab, {0x10, 0x30})); // one went, another one queued: the count alone would hide it
		CHECK(!cf::settleRoundDone(ab, {0x10, 0x20, 0x30}));
		CHECK(cf::kMaxSettleRounds >= 2);
	}

	return CHECK_RESULT();
}
