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
	CHECK(cf::savePending(pendingPath, {v6, good, /*prerelease=*/false}));
	const auto pending = cf::loadPending(pendingPath);
	CHECK(pending && isVersion(pending->version, "33.0.3-cf.6") && pending->sha256 == good);
	CHECK(pending && !pending->prerelease);
	CHECK(cf::savePending(pendingPath, {v6, good, /*prerelease=*/true}));
	const auto pendingBeta = cf::loadPending(pendingPath);
	CHECK(pendingBeta && pendingBeta->prerelease);
	// A pending.json without "prerelease" is treated as a prerelease (fails closed on Stable).
	writeFile(pendingPath, R"({"version":"33.0.3-cf.6","sha256":")" + good + R"("})");
	const auto legacy = cf::loadPending(pendingPath);
	CHECK(legacy && legacy->prerelease);
	writeFile(pendingPath, R"({"version":"nope","sha256":"x"})");
	CHECK(!cf::loadPending(pendingPath));

	// installed.json (written by the installer, Task 8 / ruling R23): {"<version>": "<sha256>"}.
	const std::string recordsJson = R"({
		"33.0.3-cf.3": "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
		"v33.0.3-cf.4": "4444444444444444444444444444444444444444444444444444444444444444",
		"33.0.3-cf.5": ")" + good +
					R"(",
		"not-a-version": "5555555555555555555555555555555555555555555555555555555555555555",
		"33.0.3-cf.8": "abc",
		"33.0.3-cf.9": "zz5555555555555555555555555555555555555555555555555555555555555g",
		"33.0.3-cf.10": 42
	})";
	const auto records = cf::parseInstalledRecords(recordsJson);
	CHECK(records.size() == 3);
	CHECK(records.count("33.0.3-cf.3") == 1 &&
	      records.at("33.0.3-cf.3") == "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
	CHECK(records.count("33.0.3-cf.4") == 1); // key normalised without the "v"
	CHECK(records.count("33.0.3-cf.5") == 1 && records.at("33.0.3-cf.5") == good);
	CHECK(records.count("not-a-version") == 0 && records.count("33.0.3-cf.8") == 0 &&
	      records.count("33.0.3-cf.9") == 0 && records.count("33.0.3-cf.10") == 0);
	CHECK(cf::parseInstalledRecords("").empty());
	CHECK(cf::parseInstalledRecords("{broken").empty());
	CHECK(cf::parseInstalledRecords("[\"33.0.3-cf.3\"]").empty());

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

	// Rollback candidates are only installers that have an installed.json record.
	CHECK(cf::recordedInstalledVersions(installed.u8string()).empty()); // no installed.json yet
	writeFile(installed / "installed.json",
		  R"({"33.0.3-cf.3": ")" + good + R"(", "33.0.3-cf.7": ")" + good + R"("})");
	const auto recorded = cf::recordedInstalledVersions(installed.u8string());
	CHECK(recorded.size() == 1); // cf.5 has no record; cf.7 has a record but no .exe file
	CHECK(isVersion(rollbackTarget(recorded, v6), "33.0.3-cf.3"));
	CHECK(cf::installedRecordFor(installed.u8string(), v3) == good);
	CHECK(cf::installedRecordFor(installed.u8string(), v5).empty());

	// install-attempt.json (R29): did the update or rollback started on exit actually install?
	const std::string attemptPath = (dir / "install-attempt.json").u8string();
	CHECK(!cf::loadInstallAttempt(attemptPath));
	CHECK(cf::saveInstallAttempt(attemptPath, {v5, v6, /*rollback=*/false}));
	const auto attempt = cf::loadInstallAttempt(attemptPath);
	CHECK(attempt && isVersion(attempt->from, "33.0.3-cf.5") && isVersion(attempt->to, "33.0.3-cf.6") &&
	      !attempt->rollback);
	CHECK(attempt && cf::attemptOutcome(*attempt, v6) == cf::AttemptOutcome::Installed);
	CHECK(attempt && cf::attemptOutcome(*attempt, v5) == cf::AttemptOutcome::NotInstalled);
	CHECK(attempt && cf::attemptOutcome(*attempt, v3) == cf::AttemptOutcome::Unrelated);
	CHECK(cf::saveInstallAttempt(attemptPath, {v6, v5, /*rollback=*/true}));
	const auto rollbackAttempt = cf::loadInstallAttempt(attemptPath);
	CHECK(rollbackAttempt && rollbackAttempt->rollback);
	CHECK(rollbackAttempt && cf::attemptOutcome(*rollbackAttempt, v5) == cf::AttemptOutcome::Installed);
	CHECK(rollbackAttempt && cf::attemptOutcome(*rollbackAttempt, v6) == cf::AttemptOutcome::NotInstalled);
	writeFile(attemptPath, R"({"from":"33.0.3-cf.5","to":"33.0.3-cf.6","kind":"other"})");
	CHECK(!cf::loadInstallAttempt(attemptPath));
	writeFile(attemptPath, R"({"from":"33.0.3-cf.5","kind":"update"})");
	CHECK(!cf::loadInstallAttempt(attemptPath));
	writeFile(attemptPath, "{broken");
	CHECK(!cf::loadInstallAttempt(attemptPath));

	// The marker line the installer logs when the settings backup fails (certifried-studio.iss).
	CHECK(cf::installLogSaysBackupFailed(
		"2026-12-11 12:00:00.000   CertiFried: update stopped: the settings backup failed\r\n"));
	CHECK(!cf::installLogSaysBackupFailed("2026-12-11 12:00:00.000   Installation process succeeded.\r\n"));
	CHECK(!cf::installLogSaysBackupFailed(""));

	std::error_code ec;
	fs::remove_all(dir, ec);

	return CHECK_RESULT();
}
