#include "update-store.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QString>

#include <nlohmann/json.hpp>

#include "path-rules.hpp" // certifried/shared (Task 3.4)

#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace cf {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

bool isSha256Hex(const std::string &hex)
{
	if (hex.size() != 64) {
		return false;
	}
	for (char c : hex) {
		if (!std::isxdigit(static_cast<unsigned char>(c))) {
			return false;
		}
	}
	return true;
}

std::string toLower(std::string s)
{
	for (char &c : s) {
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return s;
}

std::optional<json> readJsonFile(const std::string &path)
{
	std::ifstream in(fs::u8path(path), std::ios::binary);
	if (!in) {
		return std::nullopt;
	}
	std::ostringstream ss;
	ss << in.rdbuf();
	json j = json::parse(ss.str(), nullptr, /*allow_exceptions=*/false);
	if (j.is_discarded() || !j.is_object()) {
		return std::nullopt;
	}
	return j;
}

// Writes to <path>.tmp and renames over <path>, so a crash never leaves half a file.
bool writeJsonFile(const std::string &path, const json &j)
{
	const fs::path target = fs::u8path(path);
	fs::path tmp = target;
	tmp += ".tmp";

	std::error_code ec;
	if (target.has_parent_path()) {
		fs::create_directories(target.parent_path(), ec);
	}

	{
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		if (!out) {
			return false;
		}
		out << j.dump(2);
		out.flush();
		if (!out) {
			return false;
		}
	}

	fs::rename(tmp, target, ec);
	if (ec) {
		fs::remove(tmp, ec);
		return false;
	}
	return true;
}

std::string stringField(const json &obj, const char *key)
{
	auto it = obj.find(key);
	if (it == obj.end() || !it->is_string()) {
		return {};
	}
	return it->get<std::string>();
}

} // namespace

std::optional<CfVersion> rollbackTarget(const std::vector<CfVersion> &installed, const CfVersion &current,
					const std::optional<CfVersion> &minimum)
{
	std::optional<CfVersion> best;
	for (const CfVersion &v : installed) {
		if (compareVersions(v, current) >= 0) {
			continue;
		}
		if (minimum && compareVersions(v, *minimum) < 0) {
			continue;
		}
		if (!best || compareVersions(v, *best) > 0) {
			best = v;
		}
	}
	return best;
}

bool verifyFileSha256(const std::string &path, const std::string &expectedHex)
{
	if (!isSha256Hex(expectedHex)) {
		return false;
	}

	QFile file(QString::fromUtf8(path.data(), static_cast<qsizetype>(path.size())));
	if (!file.open(QIODevice::ReadOnly)) {
		return false;
	}

	QCryptographicHash hash(QCryptographicHash::Sha256);
	if (!hash.addData(&file)) {
		return false;
	}

	const QByteArray actual = hash.result().toHex();
	return actual.toStdString() == toLower(expectedHex);
}

const char *channelName(Channel c)
{
	return c == Channel::Beta ? "beta" : "stable";
}

UpdaterSettings loadSettings(const std::string &updaterJsonPath)
{
	UpdaterSettings s;
	const auto j = readJsonFile(updaterJsonPath);
	if (!j) {
		return s;
	}

	if (stringField(*j, "channel") == "beta") {
		s.channel = Channel::Beta;
	}

	auto lastCheck = j->find("lastCheck");
	if (lastCheck != j->end() && lastCheck->is_number_integer()) {
		s.lastCheck = lastCheck->get<std::int64_t>();
	}

	s.skipThrough = parseVersion(stringField(*j, "skipThrough"));
	s.declined = parseVersion(stringField(*j, "declined"));
	s.stableVersion = parseVersion(stringField(*j, "stableVersion"));
	s.electronRetire = parseRetireAnswer(stringField(*j, "electronRetire"));
	s.portableNotified = parseVersion(stringField(*j, "portableNotified"));
	return s;
}

bool saveSettings(const std::string &updaterJsonPath, const UpdaterSettings &s)
{
	json j = {{"channel", channelName(s.channel)}, {"lastCheck", s.lastCheck}};
	if (s.skipThrough) {
		j["skipThrough"] = formatVersion(*s.skipThrough);
	}
	if (s.declined) {
		j["declined"] = formatVersion(*s.declined);
	}
	if (s.stableVersion) {
		j["stableVersion"] = formatVersion(*s.stableVersion);
	}
	if (s.electronRetire != RetireAnswer::None) {
		j["electronRetire"] = retireAnswerName(s.electronRetire);
	}
	if (s.portableNotified) {
		j["portableNotified"] = formatVersion(*s.portableNotified);
	}
	return writeJsonFile(updaterJsonPath, j);
}

std::optional<PendingUpdate> loadPending(const std::string &pendingJsonPath)
{
	const auto j = readJsonFile(pendingJsonPath);
	if (!j) {
		return std::nullopt;
	}

	const auto version = parseVersion(stringField(*j, "version"));
	const std::string sha256 = toLower(stringField(*j, "sha256"));
	if (!version || !isSha256Hex(sha256)) {
		return std::nullopt;
	}

	bool prerelease = true;
	auto it = j->find("prerelease");
	if (it != j->end() && it->is_boolean()) {
		prerelease = it->get<bool>();
	}

	return PendingUpdate{*version, sha256, prerelease};
}

bool savePending(const std::string &pendingJsonPath, const PendingUpdate &p)
{
	return writeJsonFile(pendingJsonPath, json{{"version", formatVersion(p.version)},
						   {"sha256", p.sha256},
						   {"prerelease", p.prerelease}});
}

std::vector<CfVersion> listInstalledVersions(const std::string &installedDir)
{
	std::vector<CfVersion> out;
	std::error_code ec;
	fs::directory_iterator it(fs::u8path(installedDir), ec);
	if (ec) {
		return out;
	}

	for (; it != fs::directory_iterator(); it.increment(ec)) {
		if (ec) {
			break;
		}
		std::error_code fileEc;
		if (!it->is_regular_file(fileEc)) {
			continue;
		}
		const fs::path name = it->path().filename();
		if (name.extension() != ".exe") {
			continue;
		}
		if (auto v = parseVersion(name.stem().u8string())) {
			out.push_back(*v);
		}
	}
	return out;
}

std::map<std::string, std::string> parseInstalledRecords(const std::string &text)
{
	std::map<std::string, std::string> out;
	const json j = json::parse(text, nullptr, /*allow_exceptions=*/false);
	if (!j.is_object()) {
		return out;
	}
	for (auto it = j.begin(); it != j.end(); ++it) {
		const auto version = parseVersion(it.key());
		if (!version || !it.value().is_string()) {
			continue;
		}
		const std::string sha256 = toLower(it.value().get<std::string>());
		if (!isSha256Hex(sha256)) {
			continue;
		}
		out[formatVersion(*version)] = sha256;
	}
	return out;
}

namespace {

std::map<std::string, std::string> loadInstalledRecords(const std::string &installedDir)
{
	std::ifstream in(fs::u8path(installedDir) / "installed.json", std::ios::binary);
	if (!in) {
		return {};
	}
	std::ostringstream ss;
	ss << in.rdbuf();
	return parseInstalledRecords(ss.str());
}

} // namespace

std::vector<CfVersion> recordedInstalledVersions(const std::string &installedDir)
{
	const auto records = loadInstalledRecords(installedDir);
	std::vector<CfVersion> out;
	for (const CfVersion &v : listInstalledVersions(installedDir)) {
		if (records.count(formatVersion(v)) != 0) {
			out.push_back(v);
		}
	}
	return out;
}

std::string installedRecordFor(const std::string &installedDir, const CfVersion &v)
{
	const auto records = loadInstalledRecords(installedDir);
	auto it = records.find(formatVersion(v));
	return it == records.end() ? std::string() : it->second;
}

std::optional<InstallAttempt> loadInstallAttempt(const std::string &path)
{
	const auto j = readJsonFile(path);
	if (!j) {
		return std::nullopt;
	}
	const auto from = parseVersion(stringField(*j, "from"));
	const auto to = parseVersion(stringField(*j, "to"));
	const std::string kind = stringField(*j, "kind");
	auto startedAt = j->find("startedAt");
	if (!from || !to || (kind != "update" && kind != "rollback") || startedAt == j->end() ||
	    !startedAt->is_number_integer() || startedAt->get<std::int64_t>() <= 0) {
		return std::nullopt;
	}
	InstallAttempt a{*from, *to, kind == "rollback", startedAt->get<std::int64_t>()};
	// Task 3.4; absent or of the wrong type in older records: per-user, no process known.
	if (auto it = j->find("allUsers"); it != j->end() && it->is_boolean()) {
		a.allUsers = it->get<bool>();
	}
	if (auto it = j->find("setupPid");
	    it != j->end() && it->is_number_unsigned() && it->get<std::uint64_t>() <= 0xFFFFFFFFull) {
		a.setupPid = static_cast<std::uint32_t>(it->get<std::uint64_t>());
	}
	if (auto it = j->find("setupCreated");
	    it != j->end() && it->is_number_integer() && it->get<std::int64_t>() > 0) {
		a.setupCreated = it->get<std::int64_t>();
	}
	return a;
}

bool saveInstallAttempt(const std::string &path, const InstallAttempt &a)
{
	return writeJsonFile(path, json{{"from", formatVersion(a.from)},
					{"to", formatVersion(a.to)},
					{"kind", a.rollback ? "rollback" : "update"},
					{"startedAt", a.startedAt},
					{"allUsers", a.allUsers},
					{"setupPid", a.setupPid},
					{"setupCreated", a.setupCreated}});
}

bool attemptIsFresh(const InstallAttempt &a, std::int64_t now)
{
	return a.startedAt > 0 && a.startedAt <= now + 5 * 60 && now - a.startedAt <= kInstallAttemptMaxAgeSecs;
}

AttemptOutcome attemptOutcome(const InstallAttempt &a, const CfVersion &running)
{
	if (compareVersions(running, a.to) == 0) {
		return AttemptOutcome::Installed;
	}
	if (compareVersions(running, a.from) == 0) {
		return AttemptOutcome::NotInstalled;
	}
	return AttemptOutcome::Unrelated;
}

InstallLogState parseInstallLog(const std::string &logText)
{
	if (logText.find(kBackupFailedLogMarker) != std::string::npos) {
		return InstallLogState::BackupFailed;
	}
	if (logText.find(kSetupFinishedLogMarker) != std::string::npos) {
		return InstallLogState::Succeeded;
	}
	if (logText.find(kInnoLogClosedMarker) != std::string::npos) {
		return InstallLogState::EndedOther;
	}
	return InstallLogState::NotFinished;
}

bool isAllUsersInstall(const std::wstring &appDir, const std::vector<std::wstring> &programFilesDirs,
		       const std::wstring &hklmInstallLocation)
{
	if (appDir.empty()) {
		return false;
	}
	if (!hklmInstallLocation.empty() && cf_paths::samePath(appDir, hklmInstallLocation)) {
		return true;
	}
	for (const std::wstring &pf : programFilesDirs) {
		if (cf_paths::isUnderDir(appDir, pf)) {
			return true;
		}
	}
	return false;
}

std::vector<std::string> installerArguments(bool allUsers, const std::string &logPath)
{
	std::vector<std::string> args = {"/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/RELAUNCH=1"};
	if (allUsers) {
		args.push_back("/ALLUSERS");
	}
	args.push_back("/LOG=" + logPath);
	return args;
}

bool installerFitsInstall(const CfVersion &installer, bool allUsers)
{
	return !allUsers || compareVersions(installer, kMinAllUsersVersion) >= 0;
}

bool installLogProgressed(const std::string &logText)
{
	return logText.find("CertiFried:") != std::string::npos || logText.find("Backing up ") != std::string::npos ||
	       logText.find("Starting the installation process.") != std::string::npos;
}

bool adminPromptDeclined(const InstallAttempt &a, InstallLogState log, bool setupStillRunning, bool logProgressed)
{
	if (!a.allUsers || setupStillRunning) {
		return false;
	}
	return log == InstallLogState::NotFinished || (log == InstallLogState::EndedOther && !logProgressed);
}

ExitInstall exitInstall(bool portable, bool restartHandoff, bool rollbackRequested, bool pendingNewerUpdate)
{
	if (portable || restartHandoff) {
		return ExitInstall::None;
	}
	if (rollbackRequested) {
		return ExitInstall::Rollback;
	}
	return pendingNewerUpdate ? ExitInstall::Update : ExitInstall::None;
}

bool skipDeclined(const UpdaterSettings &s, const CfVersion &version, bool manualCheck)
{
	return !manualCheck && s.declined && compareVersions(*s.declined, version) == 0;
}

UpdateAction updateAction(bool portable)
{
	return portable ? UpdateAction::NotifyOnly : UpdateAction::Download;
}

bool rollbackAllowed(bool portable)
{
	return !portable;
}

std::string portableZipName(const CfVersion &v)
{
	return "CertiFried-Studio-" + formatVersion(v) + "-Portable.zip";
}

std::string portableUpdateText(const CfVersion &available, const CfVersion &current)
{
	return "CertiFried Studio " + formatVersion(available) + " is available (this copy is " + formatVersion(current) +
	       "). This is a portable copy, so it does not update itself: download " + portableZipName(available) +
	       " from the releases page (Open releases page in Tools > CertiFried updates), unzip it into a new folder "
	       "and copy this copy's config folder across.";
}

bool notifyPortable(const UpdaterSettings &s, const CfVersion &available)
{
	return !s.portableNotified || compareVersions(*s.portableNotified, available) != 0;
}

} // namespace cf
