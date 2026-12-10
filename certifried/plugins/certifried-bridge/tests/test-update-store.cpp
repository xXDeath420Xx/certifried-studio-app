#include "check.hpp"
#include "updater/update-store.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using cf::parseVersion;
using cf::rollbackTarget;
using cf::verifyFileSha256;

static void writeFile(const fs::path &p, const std::string &content)
{
	std::ofstream out(p, std::ios::binary | std::ios::trunc);
	out << content;
}

static bool isVersion(const std::optional<cf::CfVersion> &v, const char *expected)
{
	return v && cf::compareVersions(*v, *parseVersion(expected)) == 0;
}

int main()
{
	// rollbackTarget: the highest installed version below current.
	const auto v3 = *parseVersion("33.0.3-cf.3");
	const auto v5 = *parseVersion("33.0.3-cf.5");
	const auto v6 = *parseVersion("33.0.3-cf.6");
	CHECK(isVersion(rollbackTarget({v3, v5, v6}, v6), "33.0.3-cf.5"));
	CHECK(!rollbackTarget({v6}, v6));
	CHECK(isVersion(rollbackTarget({v6, v3, v5}, v6), "33.0.3-cf.5")); // order does not matter
	CHECK(!rollbackTarget({}, v6));
	CHECK(isVersion(rollbackTarget({v3, v5, v6}, v5), "33.0.3-cf.3"));

	const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
	const fs::path dir = fs::temp_directory_path() / ("cf-bridge-test-" + std::to_string(stamp));
	fs::create_directories(dir);

	// verifyFileSha256 (Review Focus 1). SHA-256("ab") computed independently.
	const fs::path ab = dir / "ab.bin";
	writeFile(ab, "ab");
	const std::string good = "fb8e20fc2e4c3f248c60c39bd652f3c1347298bb977b8b4d5903b85055620603";
	const std::string oneDigitOff = "fb8e20fc2e4c3f248c60c39bd652f3c1347298bb977b8b4d5903b85055620604";
	CHECK(verifyFileSha256(ab.u8string(), good));
	CHECK(!verifyFileSha256(ab.u8string(), oneDigitOff));
	std::string upper = good;
	std::transform(upper.begin(), upper.end(), upper.begin(), [](char c) { return (char)std::toupper(c); });
	CHECK(verifyFileSha256(ab.u8string(), upper));
	CHECK(!verifyFileSha256(ab.u8string(), ""));
	CHECK(!verifyFileSha256(ab.u8string(), good.substr(0, 63)));
	CHECK(!verifyFileSha256(ab.u8string(), good + "0"));
	CHECK(!verifyFileSha256((dir / "missing.bin").u8string(), good));
	// A truncated download ("a") fails.
	const fs::path truncated = dir / "truncated.bin";
	writeFile(truncated, "a");
	CHECK(!verifyFileSha256(truncated.u8string(), good));

	// updater.json: defaults when missing or malformed, round-trips otherwise.
	const std::string settingsPath = (dir / "updater.json").u8string();
	auto defaults = cf::loadSettings(settingsPath);
	CHECK(defaults.channel == cf::Channel::Stable && defaults.lastCheck == 0 && !defaults.skipThrough);
	cf::UpdaterSettings s;
	s.channel = cf::Channel::Beta;
	s.lastCheck = 1765400000;
	s.skipThrough = v6;
	CHECK(cf::saveSettings(settingsPath, s));
	const auto loaded = cf::loadSettings(settingsPath);
	CHECK(loaded.channel == cf::Channel::Beta);
	CHECK(loaded.lastCheck == 1765400000);
	CHECK(isVersion(loaded.skipThrough, "33.0.3-cf.6"));
	writeFile(settingsPath, "{broken");
	CHECK(cf::loadSettings(settingsPath).channel == cf::Channel::Stable);
	CHECK(std::string(cf::channelName(cf::Channel::Stable)) == "stable");
	CHECK(std::string(cf::channelName(cf::Channel::Beta)) == "beta");

	// pending.json
	const std::string pendingPath = (dir / "pending.json").u8string();
	CHECK(!cf::loadPending(pendingPath));
	CHECK(cf::savePending(pendingPath, {v6, good}));
	const auto pending = cf::loadPending(pendingPath);
	CHECK(pending && isVersion(pending->version, "33.0.3-cf.6") && pending->sha256 == good);
	writeFile(pendingPath, R"({"version":"nope","sha256":"x"})");
	CHECK(!cf::loadPending(pendingPath));

	// installed/<v>.exe listing.
	const fs::path installed = dir / "updates" / "installed";
	fs::create_directories(installed);
	writeFile(installed / "33.0.3-cf.3.exe", "x");
	writeFile(installed / "33.0.3-cf.5.exe", "x");
	writeFile(installed / "33.0.3-cf.6.txt", "x");
	writeFile(installed / "junk.exe", "x");
	fs::create_directories(installed / "33.0.3-cf.7.exe"); // a directory, not a file
	auto list = cf::listInstalledVersions(installed.u8string());
	CHECK(list.size() == 2);
	CHECK(isVersion(rollbackTarget(list, v6), "33.0.3-cf.5"));
	CHECK(cf::listInstalledVersions((dir / "nope").u8string()).empty());

	std::error_code ec;
	fs::remove_all(dir, ec);

	return CHECK_RESULT();
}
