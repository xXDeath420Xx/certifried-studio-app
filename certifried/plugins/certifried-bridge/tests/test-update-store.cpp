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

	// Fix round I1: never below the minimum rollback version (the first R29 installer, cf.37).
	const auto v30 = *parseVersion("33.0.3-cf.30");
	const auto v31 = *parseVersion("33.0.3-cf.31");
	const auto v37 = *parseVersion("33.0.3-cf.37");
	const auto v38 = *parseVersion("33.0.3-cf.38");
	const auto v39 = *parseVersion("33.0.3-cf.39");
	CHECK(isVersion(std::optional<cf::CfVersion>(cf::kMinRollbackVersion), "33.0.3-cf.37"));
	CHECK(!rollbackTarget({v30, v31}, v37, cf::kMinRollbackVersion));  // only pre-R29 installers kept
	CHECK(isVersion(rollbackTarget({v30, v31}, v37), "33.0.3-cf.31")); // what the minimum blocks
	CHECK(!rollbackTarget({v30, v31, v37}, v37, cf::kMinRollbackVersion));
	CHECK(isVersion(rollbackTarget({v30, v31, v37}, v38, cf::kMinRollbackVersion), "33.0.3-cf.37"));
	CHECK(isVersion(rollbackTarget({v31, v37, v38}, v39, cf::kMinRollbackVersion), "33.0.3-cf.38"));
	CHECK(isVersion(rollbackTarget({*parseVersion("33.1.0-cf.1")}, *parseVersion("33.1.0-cf.2"),
				       cf::kMinRollbackVersion),
			"33.1.0-cf.1")); // a later upstream line is above the minimum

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
	// Task 4.3: nothing known about the running version, and no answer about Electron Studio, by default.
	CHECK(!loaded.stableVersion && loaded.electronRetire == cf::RetireAnswer::None);
	// Task 4.3: the version last seen published as stable, and the answer about the older Electron Studio.
	s.stableVersion = v5;
	s.electronRetire = cf::RetireAnswer::Kept;
	CHECK(cf::saveSettings(settingsPath, s));
	const auto loaded2 = cf::loadSettings(settingsPath);
	CHECK(isVersion(loaded2.stableVersion, "33.0.3-cf.5"));
	CHECK(loaded2.electronRetire == cf::RetireAnswer::Kept);
	CHECK(loaded2.channel == cf::Channel::Beta && isVersion(loaded2.skipThrough, "33.0.3-cf.6"));
	s.electronRetire = cf::RetireAnswer::Removed;
	s.stableVersion.reset();
	CHECK(cf::saveSettings(settingsPath, s));
	const auto loaded3 = cf::loadSettings(settingsPath);
	CHECK(!loaded3.stableVersion && loaded3.electronRetire == cf::RetireAnswer::Removed);
	// Wrong types or unknown words read as nothing known / not answered.
	writeFile(settingsPath, R"({"channel":"stable","lastCheck":1,"stableVersion":5,"electronRetire":"maybe"})");
	const auto odd = cf::loadSettings(settingsPath);
	CHECK(!odd.stableVersion && odd.electronRetire == cf::RetireAnswer::None);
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
	const std::int64_t t0 = 1765400000;
	CHECK(cf::saveInstallAttempt(attemptPath, {v5, v6, /*rollback=*/false, t0}));
	const auto attempt = cf::loadInstallAttempt(attemptPath);
	CHECK(attempt && isVersion(attempt->from, "33.0.3-cf.5") && isVersion(attempt->to, "33.0.3-cf.6") &&
	      !attempt->rollback && attempt->startedAt == t0);
	CHECK(attempt && cf::attemptOutcome(*attempt, v6) == cf::AttemptOutcome::Installed);
	CHECK(attempt && cf::attemptOutcome(*attempt, v5) == cf::AttemptOutcome::NotInstalled);
	CHECK(attempt && cf::attemptOutcome(*attempt, v3) == cf::AttemptOutcome::Unrelated);
	CHECK(cf::saveInstallAttempt(attemptPath, {v6, v5, /*rollback=*/true, t0}));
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
	// Fix round M1: a record without startedAt (as written by cf.37) is not acted on.
	writeFile(attemptPath, R"({"from":"33.0.3-cf.5","to":"33.0.3-cf.6","kind":"update"})");
	CHECK(!cf::loadInstallAttempt(attemptPath));
	writeFile(attemptPath, R"({"from":"33.0.3-cf.5","to":"33.0.3-cf.6","kind":"update","startedAt":0})");
	CHECK(!cf::loadInstallAttempt(attemptPath));
	// Fresh for a day after it was written; 5 minutes of clock skew allowed.
	const cf::InstallAttempt fresh{v5, v6, false, t0};
	CHECK(cf::attemptIsFresh(fresh, t0));
	CHECK(cf::attemptIsFresh(fresh, t0 + 60));
	CHECK(cf::attemptIsFresh(fresh, t0 + cf::kInstallAttemptMaxAgeSecs));
	CHECK(!cf::attemptIsFresh(fresh, t0 + cf::kInstallAttemptMaxAgeSecs + 1));
	CHECK(cf::attemptIsFresh(fresh, t0 - 60));
	CHECK(!cf::attemptIsFresh(fresh, t0 - 10 * 60));
	CHECK(!cf::attemptIsFresh(cf::InstallAttempt{v5, v6, false, 0}, t0));

	// Fix round M5/M6: the Setup log's end markers (certifried-studio.iss and Inno Setup).
	const std::string running = "2026-12-11 12:00:00.000   Log opened.\r\n"
				    "2026-12-11 12:00:01.000   robocopy exit code 1\r\n";
	CHECK(cf::parseInstallLog("") == cf::InstallLogState::NotFinished);
	CHECK(cf::parseInstallLog(running) == cf::InstallLogState::NotFinished);
	CHECK(cf::parseInstallLog(running + "2026-12-11 12:00:02.000   CertiFried: update stopped: the settings "
					    "backup failed\r\n") == cf::InstallLogState::BackupFailed);
	CHECK(cf::parseInstallLog(running + "2026-12-11 12:00:02.000   CertiFried: update stopped: the settings "
					    "backup failed\r\n2026-12-11 12:00:03.000   Log closed.\r\n") ==
	      cf::InstallLogState::BackupFailed);
	CHECK(cf::parseInstallLog(running + "2026-12-11 12:00:09.000   CertiFried: setup finished: installed "
					    "33.0.3-cf.38\r\n") == cf::InstallLogState::Succeeded);
	CHECK(cf::parseInstallLog(running + "2026-12-11 12:00:09.000   Log closed.\r\n") ==
	      cf::InstallLogState::EndedOther);

	// Task 3.4: per-machine (all users) installs.
	{
		const std::vector<std::wstring> pf = {L"C:\\Program Files", L"C:\\Program Files (x86)"};
		CHECK(cf::isAllUsersInstall(L"C:\\Program Files\\CertiFried Studio App", pf, L""));
		CHECK(cf::isAllUsersInstall(L"c:/program files/certifried studio app/", pf, L""));
		CHECK(cf::isAllUsersInstall(L"D:\\Apps\\CertiFried Studio App", pf,
					    L"D:\\Apps\\CertiFried Studio App\\"));
		CHECK(!cf::isAllUsersInstall(L"C:\\Users\\me\\AppData\\Local\\Programs\\CertiFried Studio App", pf,
					     L""));
		CHECK(!cf::isAllUsersInstall(L"C:\\Users\\me\\AppData\\Local\\Programs\\CertiFried Studio App", pf,
					     L"D:\\Apps\\CertiFried Studio App"));
		CHECK(!cf::isAllUsersInstall(L"C:\\Program Files2\\CertiFried Studio App", pf, L""));
		CHECK(!cf::isAllUsersInstall(L"", pf, L""));

		// Per-user: /SILENT (Setup shows only its progress window, so an update can be seen; never a question);
		// per-machine: /ALLUSERS added (Setup asks Windows for administrator).
		const auto user = cf::installerArguments(false, "C:\\x\\last-install.log");
		const std::vector<std::string> wantUser = {"/SILENT", "/SUPPRESSMSGBOXES", "/NORESTART",
							   "/RELAUNCH=1", "/LOG=C:\\x\\last-install.log"};
		CHECK(user == wantUser);
		const auto all = cf::installerArguments(true, "C:\\x\\last-install.log");
		CHECK(all.size() == wantUser.size() + 1 && std::find(all.begin(), all.end(), "/ALLUSERS") != all.end());
		CHECK(std::find(all.begin(), all.end(), "/CURRENTUSER") == all.end());

		// Never an installer older than the first one that can install for all users.
		CHECK(!cf::installerFitsInstall(*parseVersion("33.0.3-cf.95"), true));
		CHECK(cf::installerFitsInstall(cf::kMinAllUsersVersion, true));
		CHECK(cf::installerFitsInstall(*parseVersion("33.0.3-cf.95"), false));

		// The attempt record keeps the mode and Setup's process identity; an old record reads as per-user.
		const fs::path attemptAll = dir / "attempt-all.json";
		CHECK(cf::saveInstallAttempt(attemptAll.u8string(),
					     cf::InstallAttempt{v5, v6, false, t0, true, 4242, 1337}));
		const auto loadedAll = cf::loadInstallAttempt(attemptAll.u8string());
		CHECK(loadedAll && loadedAll->allUsers && loadedAll->setupPid == 4242 &&
		      loadedAll->setupCreated == 1337);
		writeFile(attemptAll,
			  "{\"from\":\"33.0.3-cf.5\",\"to\":\"33.0.3-cf.6\",\"kind\":\"update\",\"startedAt\":" +
				  std::to_string(t0) + "}");
		const auto old = cf::loadInstallAttempt(attemptAll.u8string());
		CHECK(old && !old->allUsers && old->setupPid == 0);
		writeFile(attemptAll,
			  "{\"from\":\"33.0.3-cf.5\",\"to\":\"33.0.3-cf.6\",\"kind\":\"update\",\"startedAt\":" +
				  std::to_string(t0) + ",\"allUsers\":\"yes\",\"setupPid\":-1}");
		const auto junk = cf::loadInstallAttempt(attemptAll.u8string());
		CHECK(junk && !junk->allUsers && junk->setupPid == 0); // wrong types: ignored

		// A per-machine Setup that ended without writing its log: the administrator prompt was declined (or Setup could
		// not start). Still running, per-user, or a log with an end: not that.
		const cf::InstallAttempt a{v5, v6, false, t0, true, 4242, 1337};
		const cf::InstallAttempt u{v5, v6, false, t0, false, 4242, 1337};
		CHECK(cf::adminPromptDeclined(a, cf::InstallLogState::NotFinished, false, false));
		CHECK(!cf::adminPromptDeclined(a, cf::InstallLogState::NotFinished, true, false));
		CHECK(!cf::adminPromptDeclined(u, cf::InstallLogState::NotFinished, false, false));
		CHECK(!cf::adminPromptDeclined(a, cf::InstallLogState::Succeeded, false, true));
		CHECK(!cf::adminPromptDeclined(a, cf::InstallLogState::BackupFailed, false, true));
		// Ruling R41: the unelevated Setup may write and close the /LOG before Windows asks; a decline then reads as
		// "ended other" with none of Setup's install steps in it. Declined, so it is not tried again at every check.
		const std::string beforeRespawn =
			"2026-12-13 10:00:00.000   Log opened. (Time zone: UTC+01:00)\r\n"
			"2026-12-13 10:00:00.001   Setup version: Inno Setup version 6.7.1\r\n"
			"2026-12-13 10:00:00.002   Original Setup EXE: C:\\x\\Setup.exe\r\n"
			"2026-12-13 10:00:00.003   Setup command line: /VERYSILENT /ALLUSERS\r\n"
			"2026-12-13 10:00:05.000   Log closed.\r\n";
		CHECK(cf::parseInstallLog(beforeRespawn) == cf::InstallLogState::EndedOther);
		CHECK(!cf::installLogProgressed(beforeRespawn));
		CHECK(cf::adminPromptDeclined(a, cf::InstallLogState::EndedOther, false, false));
		// Setup got going (our PrepareToInstall line, the backup, Inno's install step) and then ended otherwise: that is a
		// real failure, reported as before, not a decline.
		CHECK(cf::installLogProgressed(
			"x\r\n2026-12-13 10:00:01.000   CertiFried: no process is running from C:\\a\r\n"));
		CHECK(cf::installLogProgressed("Backing up C:\\x to C:\\y\r\n"));
		CHECK(cf::installLogProgressed("Starting the installation process.\r\n"));
		CHECK(!cf::adminPromptDeclined(a, cf::InstallLogState::EndedOther, false, true));
		CHECK(!cf::adminPromptDeclined(u, cf::InstallLogState::EndedOther, false,
					       false)); // per-user: unchanged

		// Review I1: what the exit-time updater starts. Nothing during a Restart elevated hand-off (the update stays
		// queued for a later exit); otherwise a requested rollback first, then a pending newer update.
		CHECK(cf::exitInstall(false, false, true, true) == cf::ExitInstall::Rollback);
		CHECK(cf::exitInstall(false, false, false, true) == cf::ExitInstall::Update);
		CHECK(cf::exitInstall(false, false, false, false) == cf::ExitInstall::None);
		CHECK(cf::exitInstall(false, true, true, true) == cf::ExitInstall::None);
		CHECK(cf::exitInstall(false, true, false, true) == cf::ExitInstall::None);

		// Final review I3: a portable copy never starts Setup at exit (no update, no rollback, whatever is queued),
		// never downloads (notify only) and offers no rollback; an installed copy is unchanged.
		for (const bool handoff : {false, true}) {
			for (const bool rollback : {false, true}) {
				for (const bool pending : {false, true}) {
					CHECK(cf::exitInstall(true, handoff, rollback, pending) == cf::ExitInstall::None);
				}
			}
		}
		CHECK(cf::updateAction(true) == cf::UpdateAction::NotifyOnly);
		CHECK(cf::updateAction(false) == cf::UpdateAction::Download);
		CHECK(!cf::rollbackAllowed(true));
		CHECK(cf::rollbackAllowed(false));
		CHECK(cf::portableZipName(v6) == "CertiFried-Studio-33.0.3-cf.6-Portable.zip");
		const std::string ptext = cf::portableUpdateText(v6, *parseVersion("33.0.3-cf.5"));
		CHECK(ptext.find("33.0.3-cf.6 is available") != std::string::npos);
		CHECK(ptext.find("CertiFried-Studio-33.0.3-cf.6-Portable.zip") != std::string::npos);
		CHECK(ptext.find("releases page") != std::string::npos);
		CHECK(ptext.find("Setup") == std::string::npos);
		// The notice once per version; a newer version is said again.
		cf::UpdaterSettings ps;
		CHECK(cf::notifyPortable(ps, v6));
		ps.portableNotified = v6;
		CHECK(!cf::notifyPortable(ps, v6));
		CHECK(cf::notifyPortable(ps, *parseVersion("33.0.3-cf.7")));
		const fs::path portablePath = dir / "updater-portable.json";
		CHECK(cf::saveSettings(portablePath.u8string(), ps));
		const auto pback = cf::loadSettings(portablePath.u8string());
		CHECK(pback.portableNotified && cf::compareVersions(*pback.portableNotified, v6) == 0);
		CHECK(!cf::loadSettings((dir / "updater-declined-missing.json").u8string()).portableNotified);

		// A declined version is not downloaded again by the automatic checks (no prompt at every exit); Check now may.
		cf::UpdaterSettings s;
		s.declined = v6;
		CHECK(cf::skipDeclined(s, v6, /*manual=*/false));
		CHECK(!cf::skipDeclined(s, v6, /*manual=*/true));
		CHECK(!cf::skipDeclined(s, *parseVersion("33.0.3-cf.7"), false));
		CHECK(!cf::skipDeclined(cf::UpdaterSettings{}, v6, false));
		const fs::path settingsPath = dir / "updater-declined.json";
		CHECK(cf::saveSettings(settingsPath.u8string(), s));
		const auto back = cf::loadSettings(settingsPath.u8string());
		CHECK(back.declined && cf::compareVersions(*back.declined, v6) == 0);
	}

	std::error_code ec;
	fs::remove_all(dir, ec);

	return CHECK_RESULT();
}
