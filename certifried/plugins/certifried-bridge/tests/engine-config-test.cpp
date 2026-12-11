#include "check.hpp"
#include "engine/engine-config.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <utility>
#include <vector>

using nlohmann::json;

int main()
{
	// obs-websocket's config.json.
	{
		auto c = cf::obsFromWebsocketConfig(
			R"({"alerts_enabled":false,"auth_required":true,"server_enabled":true,"server_password":"pw1","server_port":4466})");
		CHECK(c.port == 4466 && c.password == "pw1");
		c = cf::obsFromWebsocketConfig(R"({"server_port":4455})");
		CHECK(c.port == 4455 && c.password.empty());
		c = cf::obsFromWebsocketConfig("");
		CHECK(c.port == 0 && c.password.empty());
		c = cf::obsFromWebsocketConfig("not json");
		CHECK(c.port == 0);
		c = cf::obsFromWebsocketConfig(R"({"server_port":"4455","server_password":5})");
		CHECK(c.port == 0 && c.password.empty());
		c = cf::obsFromWebsocketConfig(R"({"server_port":70000})");
		CHECK(c.port == 0);
		c = cf::obsFromWebsocketConfig(R"({"server_port":0})");
		CHECK(c.port == 0);
		c = cf::obsFromWebsocketConfig("[1,2]");
		CHECK(c.port == 0);
	}

	// The handshake: one line of JSON with exactly the engine's fields.
	{
		cf::Handshake h;
		h.userData = "C:\\Users\\u\\AppData\\Roaming\\certifried-studio-app\\studio";
		h.resourcesPath = "C:\\Apps\\CertiFried Studio App\\studio-engine";
		h.appVersion = "33.0.3-cf.40";
		h.hostExe = "C:\\Apps\\CertiFried Studio App\\bin\\64bit\\certifried-studio.exe";
		h.obs = {4455, "p\"w\nx"};
		h.token = std::string(64, 'a');
		const std::string line = cf::handshakeLine(h);
		CHECK(!line.empty() && line.back() == '\n');
		CHECK(line.find('\n') == line.size() - 1); // one line, even with a newline in the password
		const json j = json::parse(line);
		CHECK(j["v"] == 1);
		CHECK(j["userData"] == h.userData);
		CHECK(j["resourcesPath"] == h.resourcesPath);
		CHECK(j["appVersion"] == h.appVersion);
		CHECK(j["hostExe"] == h.hostExe);
		CHECK(j["obs"] == json({{"port", 4455}, {"password", "p\"w\nx"}}));
		CHECK(j["token"] == h.token);
		CHECK(j["httpPort"] == 0);
		CHECK(j.size() == 8);

		h.obs = {};
		const json k = json::parse(cf::handshakeLine(h));
		CHECK(k["obs"]["port"].is_null() && k["obs"]["password"] == "");

		// Non-ASCII paths go out as UTF-8.
		h.userData = "C:\\Users\\J\xC3\xBCrgen\\studio";
		CHECK(json::parse(cf::handshakeLine(h))["userData"] == "C:\\Users\\J\xC3\xBCrgen\\studio");
	}

	// The token rule /^[A-Za-z0-9_-]{16,256}$/ and hex.
	{
		CHECK(cf::tokenShapeOk(std::string(16, 'a')));
		CHECK(cf::tokenShapeOk(std::string(256, 'Z')));
		CHECK(cf::tokenShapeOk("abcDEF012_-abcdef"));
		CHECK(!cf::tokenShapeOk(std::string(15, 'a')));
		CHECK(!cf::tokenShapeOk(std::string(257, 'a')));
		CHECK(!cf::tokenShapeOk("abcdefghijklmnop!"));
		CHECK(!cf::tokenShapeOk("abcdefghijklmnop\n"));
		const unsigned char bytes[] = {0x00, 0x0f, 0xa5, 0xff};
		CHECK(cf::toHex(bytes, 4) == "000fa5ff");
		unsigned char key[32];
		for (int i = 0; i < 32; ++i) {
			key[i] = static_cast<unsigned char>(i * 7);
		}
		CHECK(cf::tokenShapeOk(cf::toHex(key, 32)));
		CHECK(cf::toHex(key, 32).size() == 64);
	}

	// Secrets in log text.
	{
		const std::vector<std::string> secrets{"tok123tok123tok1", "", "pw"};
		CHECK(cf::mentionsSecret("x tok123tok123tok1 y", secrets));
		CHECK(cf::mentionsSecret("the pw is", secrets));
		CHECK(!cf::mentionsSecret("tok123tok123tok", secrets));
		CHECK(!cf::mentionsSecret("nothing", std::vector<std::string>{""}));
		CHECK(!cf::mentionsSecret("", secrets));
	}

	CHECK(cf::engineLogFileName(2026, 12, 1) == "studio-engine-2026-12-01.log");
	CHECK(cf::engineLogFileName(2027, 3, 21) == "studio-engine-2027-03-21.log");

	// Line splitting: CRLF and LF, lines across chunks, a last line without a newline.
	{
		std::vector<std::pair<std::string, bool>> got;
		auto sink = [&got](std::string_view l, bool tooLong) {
			got.emplace_back(std::string(l), tooLong);
		};
		cf::LineSplitter s(16);
		const std::string in = "one\r\ntw";
		s.push(in.data(), in.size(), sink);
		const std::string in2 = "o\n\nthree";
		s.push(in2.data(), in2.size(), sink);
		CHECK(got.size() == 3);
		CHECK(got[0].first == "one" && got[1].first == "two" && got[2].first.empty());
		s.finish(sink);
		CHECK(got.size() == 4 && got[3].first == "three");
		s.finish(sink);
		CHECK(got.size() == 4);
	}

	// A line over the limit is dropped whole, even when its end arrives later; the next line is fine.
	{
		std::vector<std::pair<std::string, bool>> got;
		auto sink = [&got](std::string_view l, bool tooLong) {
			got.emplace_back(std::string(l), tooLong);
		};
		cf::LineSplitter s(8);
		const std::string a = "0123456789"; // already too long, no newline yet
		s.push(a.data(), a.size(), sink);
		CHECK(got.size() == 1 && got[0].second && got[0].first.empty());
		const std::string b = "SECRET-TAIL\nok\n";
		s.push(b.data(), b.size(), sink);
		CHECK(got.size() == 2);
		CHECK(got[1].first == "ok" && !got[1].second);
		for (const auto &g : got) {
			CHECK(g.first.find("SECRET") == std::string::npos);
		}
		// Exactly the limit is fine.
		const std::string c = "12345678\n";
		s.push(c.data(), c.size(), sink);
		CHECK(got.back().first == "12345678" && !got.back().second);
	}

	return CHECK_RESULT();
}
