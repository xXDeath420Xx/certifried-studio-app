// veyra-host (Task 5.4): the bridge's supervision of veyra-headless.exe, with cf-fake-veyra-headless in its place: no
// exe / no install answers, the install only from the app's own picker (bridge config) or the lookup, never from a
// source (security ruling), refused temp/downloads/scene folders, the exact arguments it gets (the Veyra window's own profile, the install's current version
// folder, the app's pid), the token on stdin and in the ready answer only, VEYRA_TEST_* kept out of its environment,
// restarts with backoff and one notice after 3 failures, a broken ready line, the idle quit, info() never starting it,
// and stop() ending even a child that ignores /quit (its job is closed). While nobody sees the app it goes sooner, and
// it comes back from the install found last, without a new search.

#include "loopback-http.hpp"

#include "veyra/veyra-host.hpp"

#include "check.hpp"

#include <nlohmann/json.hpp>

#include <windows.h>

#include <atomic>
#include <fstream>
#include <string>

using namespace cf::veyra;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

void writeFile(const fs::path &p, const std::string &text)
{
	fs::create_directories(p.parent_path());
	std::ofstream(p, std::ios::binary) << text;
}

struct Fixture {
	fs::path base, root, app;
	std::string version = "2.2.2-3d842f21f325";
	Fixture()
	{
		wchar_t tmp[MAX_PATH];
		GetTempPathW(MAX_PATH, tmp);
		base = fs::path(tmp) / (L"cf-veyra-host-" + std::to_wstring(GetCurrentProcessId()));
		std::error_code ec;
		fs::remove_all(base, ec);
		root = base / L"Veyra Portable";
		app = base / L"CertiFried Studio App";
		writeFile(root / L"portable-package.txt", "VEYRA_PORTABLE_V1\nNVIDIA\n");
		writeFile(root / L"current-version.txt", version + "\n\n");
		writeFile(root / L"versions" / version / L"runtime" / L"config" / L"ngx-local.json", "{}");
		writeFile(root / L"versions" / version / L"runtime" / L"experimental" / L"nvngx_dlss.dll", "x");
		fs::create_directories(app);
	}
	~Fixture()
	{
		std::error_code ec;
		fs::remove_all(base, ec);
	}
	// The bridge-config override as the folder picker leaves it (veyra-host.cpp writePathFile: the root, UTF-8).
	void chooseInApp() const { std::ofstream(base / L"veyra-folder.txt", std::ios::binary) << root.u8string(); }
	void forgetChoice() const
	{
		std::error_code ec;
		fs::remove(base / L"veyra-folder.txt", ec);
	}
	HostConfig config(const fs::path &exe) const
	{
		HostConfig c;
		c.exe = exe;
		c.appDir = app;
		c.memoryFile = base / L"veyra-install.txt";
		c.overrideFile = base / L"veyra-folder.txt";
		c.skipMachineLookups = true;
		c.wantedFor = std::chrono::milliseconds(1500);
		c.idleQuit = std::chrono::milliseconds(2500);
		c.unseenQuit = std::chrono::milliseconds(1600);
		c.readyTimeout = std::chrono::milliseconds(3000);
		c.quitGrace = std::chrono::milliseconds(1000);
		return c;
	}
};

json parse(const std::string &s)
{
	return json::parse(s, nullptr, false);
}

// Calls ensure() every 100 ms (a source that wants Veyra) until `done` or `ms` pass.
template<class F> json ensureUntil(VeyraHost &host, F done, DWORD ms)
{
	json j;
	const ULONGLONG until = GetTickCount64() + ms;
	do {
		j = parse(host.ensure());
		if (done(j)) {
			return j;
		}
		Sleep(100);
	} while (GetTickCount64() < until);
	return j;
}

bool processEnds(uint32_t pid, DWORD ms)
{
	if (!pid) {
		return true;
	}
	HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
	if (!h) {
		return true;
	}
	const bool ended = WaitForSingleObject(h, ms) == WAIT_OBJECT_0;
	CloseHandle(h);
	return ended;
}

void setMode(const wchar_t *mode)
{
	SetEnvironmentVariableW(L"CF_FAKE_HEADLESS_MODE", mode);
}

void noExeNoInstall(const Fixture &f)
{
	setMode(nullptr);
	f.chooseInApp();
	{
		VeyraHost host(f.config(f.app / L"missing.exe"), {});
		const json j = ensureUntil(host, [](const json &x) { return x["state"] == "no_exe"; }, 3000);
		CHECK(j["state"] == "no_exe");
		CHECK(host.starts() == 0);
	}
	{
		// Security ruling: with nothing chosen in the app, an install that exists (a scratch folder with a versions\x\
		// layout, as a shared scene collection could name) is not found: no source input reaches the lookup at all.
		f.forgetChoice();
		VeyraHost host(f.config(CF_FAKE_HEADLESS), {});
		const json j = ensureUntil(host, [](const json &x) { return x["state"] == "no_install"; }, 3000);
		CHECK(j["state"] == "no_install");
		CHECK(j["install"]["found"] == false);
		CHECK(host.starts() == 0);
		// The app's own folder picker (bridge config) names it: info() finds it without starting anything.
		std::string why;
		CHECK(!host.setOverrideFolder(f.app, why) && why.find("not a Veyra install") != std::string::npos);
		CHECK(!fs::exists(f.base / L"veyra-folder.txt"));
		CHECK(host.setOverrideFolder(f.root / L"versions" / f.version, why)); // a folder inside the install names it
		CHECK(host.overrideFolder() == f.root);
		const json i = parse(host.info());
		CHECK(i["install"]["found"] == true && i["install"]["nvidia"] == true && i["install"]["amd"] == false);
		CHECK(!i.contains("token"));
		host.clearOverride();
		CHECK(host.overrideFolder().empty());
		CHECK(parse(host.info())["install"]["found"] == false);
	}
	{
		// A runtime root in a refused folder (%TEMP%, Downloads, scene collections) is never used, however it was named.
		HostConfig c = f.config(CF_FAKE_HEADLESS);
		c.refusedDirs = {f.base};
		VeyraHost host(c, {});
		std::string why;
		CHECK(!host.setOverrideFolder(f.root, why) && why.find("cannot be used from this folder") != std::string::npos);
		f.chooseInApp(); // an override file that names it anyway
		const json j = ensureUntil(host, [](const json &x) { return x["state"] == "failed"; }, 3000);
		CHECK(j["state"] == "failed");
		CHECK(j.value("text", "").rfind("Veyra cannot be used from this folder: ", 0) == 0);
		Sleep(800);
		CHECK(host.starts() == 0);
	}
	f.chooseInApp();
	{
		VeyraHost host(f.config(CF_FAKE_HEADLESS), {});
		const json i = parse(host.info());
		CHECK(i["state"] == "off");
		Sleep(1500);
		CHECK(host.starts() == 0);
	}
}

void startsWithTheRightArguments(const Fixture &f)
{
	setMode(nullptr);
	SetEnvironmentVariableW(L"VEYRA_TEST_ALLOW_WARP", L"1");
	SetEnvironmentVariableW(L"veyra_test_headless_replay", L"x.mkv");
	std::vector<std::string> lines;
	HostCallbacks cb;
	std::mutex m;
	cb.log = [&](const std::string &l) {
		std::lock_guard<std::mutex> lock(m);
		lines.push_back(l);
	};
	VeyraHost host(f.config(CF_FAKE_HEADLESS), cb);
	const json j = ensureUntil(host, [](const json &x) { return x["state"] == "ready"; }, 8000);
	CHECK(j["state"] == "ready");
	CHECK(j["port"].is_number_integer() && j["port"].get<int>() > 0);
	CHECK(j["session"].is_string() && j["session"].get<std::string>().size() == 16);
	CHECK(j["token"].is_string() && j["token"].get<std::string>().size() == 64);
	CHECK(j["install"]["found"] == true && j["install"]["nvidia"] == true);
	CHECK(host.starts() == 1);
	const std::string token = j.value("token", "");
	const cf_http::Response r = cf_http::request(j.value("port", 0), "GET", "/status", token, nullptr, 3000);
	CHECK(r.answered && r.status == 200);
	const json s = parse(r.body);
	CHECK(s.value("session", "") == j.value("session", ""));
	CHECK(fs::u8path(s.value("dataDir", "")) == f.root / L"runtime_local" / L"user-data-2.0.0");
	CHECK(fs::u8path(s.value("runtimeRoot", "")) == f.root / L"versions" / f.version);
	CHECK(s.value("parentPid", "") == std::to_string(GetCurrentProcessId()));
	CHECK(s.value("envClean", false));
	// A wrong token is refused by the child; the host passed the right one.
	CHECK(cf_http::request(j.value("port", 0), "GET", "/status", "wrong-token-123456", nullptr, 3000).status == 401);
	// The token is in no log line.
	{
		std::lock_guard<std::mutex> lock(m);
		for (const auto &l : lines) {
			CHECK(l.find(token) == std::string::npos);
		}
	}
	// A named folder is not remembered (only an install found by itself is).
	CHECK(!fs::exists(f.base / L"veyra-install.txt"));
	// Final review m5: the diagnostics file gets the running install's headless.log and the token to remove.
	CHECK(host.headlessLog() == f.root / L"runtime_local" / L"user-data-2.0.0" / L"headless.log");
	CHECK(host.tokenForScrub() == token);
	// The child ends with stop().
	const uint32_t pid = host.childPid();
	CHECK(pid != 0);
	host.stop();
	CHECK(host.tokenForScrub().empty());
	CHECK(processEnds(pid, 3000));
	CHECK(parse(host.ensure())["state"] == "off");
	Sleep(800);
	CHECK(host.starts() == 1); // never again after stop()
	SetEnvironmentVariableW(L"VEYRA_TEST_ALLOW_WARP", nullptr);
	SetEnvironmentVariableW(L"veyra_test_headless_replay", nullptr);
}

void restartsWithBackoff(const Fixture &f)
{
	setMode(L"crash");
	std::atomic<int> notices{0};
	HostCallbacks cb;
	cb.notice = [&](const std::string &text) {
		CHECK(text.find("not affected") != std::string::npos);
		++notices;
	};
	VeyraHost host(f.config(CF_FAKE_HEADLESS), cb);
	const ULONGLONG t0 = GetTickCount64();
	ensureUntil(host, [&](const json &) { return notices.load() > 0; }, 15000);
	const ULONGLONG took = GetTickCount64() - t0;
	CHECK(notices.load() == 1);
	CHECK(host.starts() >= 3);
	// Backoff 1 s, then 2 s between the three starts: not a tight loop.
	CHECK(took >= 3000);
	host.stop();
	setMode(nullptr);
}

void brokenReadyLine(const Fixture &f)
{
	setMode(L"badready");
	VeyraHost host(f.config(CF_FAKE_HEADLESS), {});
	const json j = ensureUntil(host, [](const json &x) { return x["state"] == "failed"; }, 6000);
	CHECK(j["state"] == "failed");
	CHECK(j.value("text", "") == "Veyra could not be started.");
	CHECK(!j.contains("token"));
	host.stop();
	setMode(L"silent");
	HostConfig c = f.config(CF_FAKE_HEADLESS);
	c.readyTimeout = std::chrono::milliseconds(1000);
	VeyraHost silent(c, {});
	const json s = ensureUntil(silent, [](const json &x) { return x["state"] == "failed"; }, 6000);
	CHECK(s["state"] == "failed");
	silent.stop();
	setMode(nullptr);
}

void idleQuitAndStop(const Fixture &f)
{
	setMode(nullptr);
	VeyraHost host(f.config(CF_FAKE_HEADLESS), {});
	const json j = ensureUntil(host, [](const json &x) { return x["state"] == "ready"; }, 8000);
	CHECK(j["state"] == "ready");
	const uint32_t pid = host.childPid();
	// No more ensure(): after idleQuit (2.5 s here) it is asked to quit, and not started again.
	CHECK(processEnds(pid, 6000));
	Sleep(1000);
	CHECK(host.childPid() == 0);
	CHECK(host.starts() == 1);
	CHECK(parse(host.info())["state"] == "off");
	host.stop();

	// A child that ignores /quit: stop() still ends it (its job is closed) within the grace.
	setMode(L"deaf");
	VeyraHost deaf(f.config(CF_FAKE_HEADLESS), {});
	const json d = ensureUntil(deaf, [](const json &x) { return x["state"] == "ready"; }, 8000);
	CHECK(d["state"] == "ready");
	const uint32_t deafPid = deaf.childPid();
	const ULONGLONG t0 = GetTickCount64();
	deaf.stop();
	CHECK(GetTickCount64() - t0 < 3000);
	CHECK(processEnds(deafPid, 2000));
	setMode(nullptr);
}

void restAndBack(const Fixture &f)
{
	setMode(nullptr);
	f.chooseInApp();
	HostConfig c = f.config(CF_FAKE_HEADLESS);
	c.idleQuit = std::chrono::minutes(5);
	VeyraHost host(c, {});
	const auto ready = [](const json &x) { return x["state"] == "ready"; };
	CHECK(ensureUntil(host, ready, 8000)["state"] == "ready");
	uint32_t pid = host.childPid();
	// The app is used (nobody said otherwise): it stays for a scene switch back.
	CHECK(!processEnds(pid, 2500));
	// Nobody sees it and nothing goes out: it ends long before the five minutes, and its memory is free.
	host.setAppUsed(false);
	CHECK(processEnds(pid, 6000));
	// While a source still wants it (its setting says so), it stays although nobody sees the app.
	CHECK(ensureUntil(host, ready, 8000)["state"] == "ready");
	pid = host.childPid();
	ensureUntil(host, [](const json &) { return false; }, 2500);
	CHECK(host.childPid() == pid);
	CHECK(processEnds(pid, 6000));
	// Back again, later than an answer of a search is reused: a new search would find nothing now, but the install is
	// still where it was, so it starts from there at once.
	Sleep(5200);
	f.forgetChoice();
	host.setAppUsed(true);
	CHECK(ensureUntil(host, ready, 3000)["state"] == "ready");
	CHECK(host.starts() == 3);
	host.stop();
	f.chooseInApp();
}

} // namespace

int main()
{
	Fixture f;
	noExeNoInstall(f);
	startsWithTheRightArguments(f);
	restartsWithBackoff(f);
	brokenReadyLine(f);
	idleQuitAndStop(f);
	restAndBack(f);
	return CHECK_RESULT();
}
