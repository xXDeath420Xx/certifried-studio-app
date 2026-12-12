// obs-websocket's config.json (Task 2.11): the server on, a password, auth on, the person's port and password kept, and
// the "Allow other devices" switch; read and written safely (atomic replace, corrupt kept as .bad, locked left alone).
#include "check.hpp"
#include "services/ws-config.hpp"

#include <nlohmann/json.hpp>

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>

using nlohmann::json;
namespace fs = std::filesystem;

namespace {

bool alnum24(const std::string &s)
{
	if (s.size() != 24) {
		return false;
	}
	for (char c : s) {
		const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
		if (!ok) {
			return false;
		}
	}
	return true;
}

std::string readAll(const fs::path &p)
{
	std::ifstream in(p, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeAll(const fs::path &p, const std::string &bytes)
{
	std::ofstream out(p, std::ios::binary | std::ios::trunc);
	out << bytes;
}

fs::path freshDir()
{
	wchar_t tmp[MAX_PATH + 1];
	const DWORD n = GetTempPathW(MAX_PATH + 1, tmp);
	fs::path dir = fs::path(std::wstring(tmp, n)) /
		       (L"cf-ws-config-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
			std::to_wstring(GetTickCount64()));
	fs::remove_all(dir);
	fs::create_directories(dir);
	return dir;
}

bool onlyFile(const fs::path &dir, const std::set<std::wstring> &names)
{
	std::set<std::wstring> seen;
	for (const auto &e : fs::directory_iterator(dir)) {
		seen.insert(e.path().filename().wstring());
	}
	return seen == names;
}

const auto fixedPassword = []() { return std::string("Abcdefghijklmnop01234567"); };

} // namespace

int main()
{
	// The generator: 24 characters of [A-Za-z0-9], different every time, every class shows up.
	{
		std::set<std::string> seen;
		bool upper = false, lower = false, digit = false;
		for (int i = 0; i < 200; ++i) {
			const std::string p = cf::newWebsocketPassword();
			CHECK(alnum24(p));
			CHECK(cf::websocketPasswordShapeOk(p));
			seen.insert(p);
			for (char c : p) {
				upper = upper || (c >= 'A' && c <= 'Z');
				lower = lower || (c >= 'a' && c <= 'z');
				digit = digit || (c >= '0' && c <= '9');
			}
		}
		CHECK(seen.size() == 200);
		CHECK(upper && lower && digit);
		CHECK(!cf::websocketPasswordShapeOk(""));
		CHECK(!cf::websocketPasswordShapeOk("Abcdefghijklmnop0123456"));   // 23
		CHECK(!cf::websocketPasswordShapeOk("Abcdefghijklmnop012345678")); // 25
		CHECK(!cf::websocketPasswordShapeOk("Abcdefghijklmnop0123456_"));
	}

	// Empty password: a new one; auth and server on; the port and every other key kept.
	{
		const json in = {{"alerts_enabled", false},  {"auth_required", true}, {"first_load", false},
				 {"server_enabled", true},   {"server_password", ""}, {"server_port", 4455},
				 {"cf_allow_lan", true},     {"something_new", {1, 2}}};
		const json out = cf::ensureWebsocketConfig(in);
		CHECK(out["server_password"].is_string() && alnum24(out["server_password"].get<std::string>()));
		CHECK(out["auth_required"] == true && out["server_enabled"] == true);
		CHECK(out["server_port"] == 4455);
		CHECK(out["alerts_enabled"] == false && out["first_load"] == false && out["cf_allow_lan"] == true);
		CHECK(out["something_new"] == json({1, 2}));
		CHECK(out.size() == in.size());
	}

	// An existing password is kept, byte for byte (also one that is not 24 alphanumerics: it is the person's).
	{
		const json in = {{"server_password", "my own pass with spaces & ü"}, {"server_port", 42069},
				 {"auth_required", true}, {"server_enabled", true}};
		const json out = cf::ensureWebsocketConfig(in, []() -> std::string {
			CHECK(false); // never asked for one
			return "Abcdefghijklmnop01234567";
		});
		CHECK(out == in);
	}

	// Auth off -> on, server off -> on; the person's port and password kept.
	{
		const json in = {{"server_password", "kept"}, {"server_port", 4466}, {"auth_required", false},
				 {"server_enabled", false}};
		const json out = cf::ensureWebsocketConfig(in);
		CHECK(out["auth_required"] == true && out["server_enabled"] == true);
		CHECK(out["server_password"] == "kept" && out["server_port"] == 4466);
	}

	// The port is never added, changed or "fixed": whatever is there stays (obs-websocket uses 4455 when missing).
	{
		CHECK(!cf::ensureWebsocketConfig(json::object(), fixedPassword).contains("server_port"));
		const json odd = {{"server_port", "4455"}, {"server_password", "x"}};
		CHECK(cf::ensureWebsocketConfig(odd)["server_port"] == "4455");
	}

	// Missing, non-string and non-boolean values; non-object input counts as {}.
	{
		const json a = cf::ensureWebsocketConfig(json::object(), fixedPassword);
		CHECK(a == json({{"server_enabled", true}, {"auth_required", true},
				 {"server_password", "Abcdefghijklmnop01234567"}}));
		const json b = cf::ensureWebsocketConfig(json({{"server_password", 1234}, {"auth_required", "yes"}}),
							 fixedPassword);
		CHECK(b["server_password"] == "Abcdefghijklmnop01234567" && b["auth_required"] == true);
		for (const json &bad : {json(nullptr), json::array({1}), json(5), json("text")}) {
			CHECK(cf::ensureWebsocketConfig(bad, fixedPassword) == a);
		}
	}

	// A generator that fails (or gives a bad shape) changes nothing: never auth with an empty password.
	{
		const json in = {{"server_password", ""}, {"server_enabled", false}, {"auth_required", false}};
		CHECK(cf::ensureWebsocketConfig(in, []() { return std::string(); }) == in);
		CHECK(cf::ensureWebsocketConfig(in, []() { return std::string("short"); }) == in);
		CHECK(cf::ensureWebsocketConfig(json(nullptr), []() { return std::string(); }) == json::object());
	}

	// cf_allow_lan: only a real true counts.
	{
		CHECK(cf::websocketAllowLan(json({{"cf_allow_lan", true}})));
		CHECK(!cf::websocketAllowLan(json({{"cf_allow_lan", false}})));
		CHECK(!cf::websocketAllowLan(json({{"cf_allow_lan", "true"}})));
		CHECK(!cf::websocketAllowLan(json({{"cf_allow_lan", 1}})));
		CHECK(!cf::websocketAllowLan(json::object()));
		CHECK(!cf::websocketAllowLan(json::array({true})));
		const json in = {{"server_password", "p"}, {"server_port", 1}};
		const json on = cf::withAllowLan(in, true);
		CHECK(on["cf_allow_lan"] == true && on["server_password"] == "p" && on["server_port"] == 1);
		CHECK(cf::withAllowLan(on, false)["cf_allow_lan"] == false);
		CHECK(cf::withAllowLan(json(nullptr), true) == json({{"cf_allow_lan", true}}));
	}

	// Files.
	const fs::path dir = freshDir();
	const fs::path file = dir / L"config.json";

	// Absent: made, with the server on and a new password; no temp file left.
	{
		CHECK(cf::readWebsocketConfig(file).status == cf::WsFileStatus::Absent);
		CHECK(cf::readWebsocketConfig(dir / L"no-such-folder" / L"config.json").status ==
		      cf::WsFileStatus::Absent);
		const auto r = cf::ensureWebsocketConfigFile(file);
		CHECK(r.ok && r.written && r.generated && !r.allowLan && !r.forcedServer && !r.forcedAuth); // no file: nothing "back on"
		CHECK(r.message.find("password") != std::string::npos);
		const auto f = cf::readWebsocketConfig(file);
		CHECK(f.status == cf::WsFileStatus::Ok);
		CHECK(f.json["server_enabled"] == true && f.json["auth_required"] == true);
		CHECK(alnum24(f.json["server_password"].get<std::string>()));
		CHECK(r.message.find(f.json["server_password"].get<std::string>()) == std::string::npos);
		CHECK(onlyFile(dir, {L"config.json"}));
		// A second start changes nothing and writes nothing.
		const std::string before = readAll(file);
		const auto again = cf::ensureWebsocketConfigFile(file);
		CHECK(again.ok && !again.written && !again.generated);
		CHECK(readAll(file) == before);
	}

	// The person's own file (copied from stock OBS): port and password kept, auth and server turned on.
	{
		writeAll(file, R"({"alerts_enabled":true,"auth_required":false,"first_load":false,"server_enabled":false,)"
			       R"("server_password":"Owner-Pass-1","server_port":42069})");
		const auto r = cf::ensureWebsocketConfigFile(file);
		CHECK(r.ok && r.written && !r.generated && r.forcedServer && r.forcedAuth);
		const json j = cf::readWebsocketConfig(file).json;
		CHECK(j["server_password"] == "Owner-Pass-1" && j["server_port"] == 42069);
		CHECK(j["auth_required"] == true && j["server_enabled"] == true && j["alerts_enabled"] == true);
		CHECK(r.message.find("Owner-Pass-1") == std::string::npos);
		CHECK(onlyFile(dir, {L"config.json"}));
	}

	// The real first run: obs-websocket (a core module, loaded before the bridge) finds no config.json, makes its own
	// 16-character password and saves the file with the server off. The bridge keeps that password and turns the server
	// on (forcedServer: the one-line log).
	{
		writeAll(file, R"({"alerts_enabled":false,"auth_required":true,"first_load":false,"server_enabled":false,)"
			       R"("server_password":"Ab3dEf6hIj9kLm2n","server_port":4455})");
		const auto r = cf::ensureWebsocketConfigFile(file, []() -> std::string {
			CHECK(false); // obs-websocket's own password is kept
			return "Abcdefghijklmnop01234567";
		});
		CHECK(r.ok && r.written && !r.generated && r.forcedServer && !r.forcedAuth);
		const json j = cf::readWebsocketConfig(file).json;
		CHECK(j["server_password"] == "Ab3dEf6hIj9kLm2n" && j["server_enabled"] == true && j["auth_required"] == true);
		const auto again = cf::ensureWebsocketConfigFile(file);
		CHECK(again.ok && !again.written && !again.forcedServer && !again.forcedAuth);
	}

	// A UTF-8 BOM (Notepad) still reads.
	{
		writeAll(file, "\xEF\xBB\xBF{\"server_password\":\"bom\",\"server_enabled\":true,\"auth_required\":true}");
		const auto f = cf::readWebsocketConfig(file);
		CHECK(f.status == cf::WsFileStatus::Ok && f.json["server_password"] == "bom");
	}

	// Corrupt: kept as config.json.bad, then replaced by a working file.
	{
		writeAll(file, "{\"server_password\": \"half");
		CHECK(cf::readWebsocketConfig(file).status == cf::WsFileStatus::Corrupt);
		const auto r = cf::ensureWebsocketConfigFile(file, fixedPassword);
		CHECK(r.ok && r.written && r.generated);
		CHECK(readAll(dir / L"config.json.bad") == "{\"server_password\": \"half");
		CHECK(cf::readWebsocketConfig(file).json["server_password"] == "Abcdefghijklmnop01234567");
		writeAll(file, "[1,2,3]");
		CHECK(cf::readWebsocketConfig(file).status == cf::WsFileStatus::Corrupt);
		CHECK(cf::ensureWebsocketConfigFile(file, fixedPassword).ok);
		CHECK(readAll(dir / L"config.json.bad") == "[1,2,3]");
		fs::remove(dir / L"config.json.bad");
	}

	// Locked by another program: unreadable, left alone, not ok (tried again at the next start).
	{
		writeAll(file, R"({"server_password":"","server_enabled":false})");
		HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
				       nullptr);
		CHECK(h != INVALID_HANDLE_VALUE);
		CHECK(cf::readWebsocketConfig(file).status == cf::WsFileStatus::Unreadable);
		const auto r = cf::ensureWebsocketConfigFile(file, fixedPassword);
		CHECK(!r.ok && !r.written);
		const auto s = cf::setWebsocketAllowLan(file, true);
		CHECK(!s.ok && !s.written);
		CloseHandle(h);
		CHECK(readAll(file) == R"({"server_password":"","server_enabled":false})");
		CHECK(onlyFile(dir, {L"config.json"}));
	}

	// Too large: unreadable, untouched.
	{
		writeAll(file, "{\"pad\":\"" + std::string(cf::kWsConfigMaxBytes, 'x') + "\"}");
		const auto size = fs::file_size(file);
		CHECK(cf::readWebsocketConfig(file).status == cf::WsFileStatus::Unreadable);
		CHECK(!cf::ensureWebsocketConfigFile(file, fixedPassword).ok);
		CHECK(fs::file_size(file) == size);
	}

	// A failing generator: nothing written.
	{
		writeAll(file, R"({"server_password":""})");
		const auto r = cf::ensureWebsocketConfigFile(file, []() { return std::string(); });
		CHECK(!r.ok && !r.written);
		CHECK(readAll(file) == R"({"server_password":""})");
	}

	// The Tools menu switch: only cf_allow_lan changes; refused on a corrupt file.
	{
		writeAll(file, R"({"server_password":"keep-me","server_port":4455,"auth_required":true,"server_enabled":true})");
		auto r = cf::setWebsocketAllowLan(file, true);
		CHECK(r.ok && r.written && r.allowLan);
		json j = cf::readWebsocketConfig(file).json;
		CHECK(j["cf_allow_lan"] == true && j["server_password"] == "keep-me" && j["server_port"] == 4455);
		CHECK(cf::ensureWebsocketConfigFile(file).allowLan);
		r = cf::setWebsocketAllowLan(file, false);
		CHECK(r.ok && !r.allowLan);
		CHECK(cf::readWebsocketConfig(file).json["cf_allow_lan"] == false);
		writeAll(file, "not json");
		r = cf::setWebsocketAllowLan(file, true);
		CHECK(!r.ok && !r.written);
		CHECK(readAll(file) == "not json");
		fs::remove(file);
		r = cf::setWebsocketAllowLan(file, true); // absent: the switch alone; the next start adds the rest
		CHECK(r.ok && cf::readWebsocketConfig(file).json == json({{"cf_allow_lan", true}}));
		CHECK(onlyFile(dir, {L"config.json"}));
	}

	// The atomic write: replaces, makes the folder, reports a reason when the target cannot be replaced.
	{
		std::string err;
		CHECK(cf::writeFileAtomically(dir / L"sub" / L"a.json", "one", &err));
		CHECK(cf::writeFileAtomically(dir / L"sub" / L"a.json", "two", &err));
		CHECK(readAll(dir / L"sub" / L"a.json") == "two");
		CHECK(onlyFile(dir / L"sub", {L"a.json"}));
		fs::create_directories(dir / L"sub" / L"isdir");
		CHECK(!cf::writeFileAtomically(dir / L"sub" / L"isdir", "x", &err));
		CHECK(!err.empty());
		CHECK(onlyFile(dir / L"sub", {L"a.json", L"isdir"}));
	}

	std::error_code ec;
	fs::remove_all(dir, ec);
	return CHECK_RESULT();
}
