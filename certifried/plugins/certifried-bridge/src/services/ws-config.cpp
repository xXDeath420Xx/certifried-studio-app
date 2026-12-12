#include "ws-config.hpp"

#include <windows.h>
#include <bcrypt.h>

#include <chrono>
#include <thread>

namespace cf {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
constexpr unsigned kAlphabetSize = sizeof(kAlphabet) - 1; // 62
// The largest multiple of 62 that fits a byte: bytes at or above it are dropped, so every character is equally likely.
constexpr unsigned kUnbiasedLimit = 256 - (256 % kAlphabetSize); // 248

bool isAlnum(char c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

json asObject(const json &config)
{
	return config.is_object() ? config : json::object();
}

bool needsPassword(const json &config)
{
	const auto it = config.find("server_password");
	return it == config.end() || !it->is_string() || it->get_ref<const std::string &>().empty();
}

std::string lastErrorText(const char *what)
{
	const DWORD err = GetLastError();
	return std::string(what) + " failed (" + std::to_string(err) + ")";
}

void setError(std::string *error, std::string text)
{
	if (error) {
		*error = std::move(text);
	}
}

std::string dumpConfig(const json &config)
{
	// The parser only gives valid UTF-8, and the strings we add are ASCII, so this does not throw; replace just in case.
	return config.dump(2, ' ', false, json::error_handler_t::replace) + "\n";
}

} // namespace

std::string newWebsocketPassword()
{
	std::string out;
	out.reserve(kWsPasswordLength);
	// 62/256 of the bytes are dropped on average about 3%; 8 rounds of 64 bytes are far more than ever needed.
	for (int round = 0; round < 8 && out.size() < kWsPasswordLength; ++round) {
		unsigned char bytes[64];
		if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
			SecureZeroMemory(bytes, sizeof(bytes));
			return {};
		}
		for (unsigned char b : bytes) {
			if (out.size() == kWsPasswordLength) {
				break;
			}
			if (b < kUnbiasedLimit) {
				out.push_back(kAlphabet[b % kAlphabetSize]);
			}
		}
		SecureZeroMemory(bytes, sizeof(bytes));
	}
	return out.size() == kWsPasswordLength ? out : std::string();
}

bool websocketPasswordShapeOk(const std::string &password)
{
	if (password.size() != kWsPasswordLength) {
		return false;
	}
	for (char c : password) {
		if (!isAlnum(c)) {
			return false;
		}
	}
	return true;
}

json ensureWebsocketConfig(const json &config, const std::function<std::string()> &newPassword)
{
	json out = asObject(config);
	if (needsPassword(out)) {
		std::string password = newPassword ? newPassword() : std::string();
		if (!websocketPasswordShapeOk(password)) {
			return asObject(config);
		}
		out["server_password"] = std::move(password);
	}
	out["server_enabled"] = true;
	out["auth_required"] = true;
	return out;
}

bool websocketAllowLan(const json &config)
{
	if (!config.is_object()) {
		return false;
	}
	const auto it = config.find("cf_allow_lan");
	return it != config.end() && it->is_boolean() && it->get<bool>();
}

json withAllowLan(const json &config, bool allow)
{
	json out = asObject(config);
	out["cf_allow_lan"] = allow;
	return out;
}

WsFile readWebsocketConfig(const fs::path &file)
{
	WsFile out;
	HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		const DWORD err = GetLastError();
		out.status = (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? WsFileStatus::Absent
											   : WsFileStatus::Unreadable;
		return out;
	}
	LARGE_INTEGER size{};
	if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 ||
	    static_cast<unsigned long long>(size.QuadPart) > kWsConfigMaxBytes) {
		CloseHandle(h);
		out.status = WsFileStatus::Unreadable;
		return out;
	}
	std::string bytes(static_cast<std::size_t>(size.QuadPart), '\0');
	std::size_t got = 0;
	bool ok = true;
	while (got < bytes.size()) {
		DWORD n = 0;
		if (!ReadFile(h, bytes.data() + got, static_cast<DWORD>(bytes.size() - got), &n, nullptr)) {
			ok = false;
			break;
		}
		if (n == 0) {
			break; // shorter than it said (someone is rewriting it): parse what is there
		}
		got += n;
	}
	CloseHandle(h);
	if (!ok) {
		out.status = WsFileStatus::Unreadable;
		return out;
	}
	bytes.resize(got);
	json parsed = json::parse(bytes, nullptr, /*allow_exceptions=*/false, /*ignore_comments=*/false);
	out.bytes = std::move(bytes);
	if (parsed.is_discarded() || !parsed.is_object()) {
		out.status = WsFileStatus::Corrupt;
		return out;
	}
	out.status = WsFileStatus::Ok;
	out.json = std::move(parsed);
	return out;
}

bool writeFileAtomically(const fs::path &file, const std::string &bytes, std::string *error)
{
	std::error_code ec;
	if (file.has_parent_path()) {
		fs::create_directories(file.parent_path(), ec);
		if (ec) {
			setError(error, "the folder could not be made (" + std::to_string(ec.value()) + ")");
			return false;
		}
	}
	fs::path tmp = file;
	tmp += L".cf-tmp";

	HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		setError(error, lastErrorText("creating the temporary file"));
		return false;
	}
	std::size_t done = 0;
	bool ok = true;
	while (ok && done < bytes.size()) {
		DWORD n = 0;
		ok = WriteFile(h, bytes.data() + done, static_cast<DWORD>(bytes.size() - done), &n, nullptr) != FALSE && n > 0;
		done += n;
	}
	if (!ok) {
		setError(error, lastErrorText("writing"));
	} else if (!FlushFileBuffers(h)) {
		ok = false;
		setError(error, lastErrorText("flushing"));
	}
	CloseHandle(h);

	if (ok) {
		ok = false;
		// A virus scanner or indexer may hold the old file for a moment: at most 5 tries over about 0.4 s.
		for (int attempt = 0; attempt < 5 && !ok; ++attempt) {
			if (attempt > 0) {
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
			}
			ok = MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
			if (!ok) {
				setError(error, lastErrorText("replacing the file"));
			}
		}
	}
	if (!ok) {
		DeleteFileW(tmp.c_str());
	}
	return ok;
}

WsEnsureResult ensureWebsocketConfigFile(const fs::path &file, const std::function<std::string()> &newPassword)
{
	WsEnsureResult r;
	try {
		WsFile current = readWebsocketConfig(file);
		if (current.status == WsFileStatus::Unreadable) {
			r.message = "obs-websocket's config.json cannot be read right now; left as it is (tried again at the "
				    "next start)";
			return r;
		}
		if (current.status == WsFileStatus::Corrupt) {
			std::string error;
			fs::path bad = file;
			bad += L".bad";
			if (!writeFileAtomically(bad, current.bytes, &error)) {
				r.message = "obs-websocket's config.json is not valid JSON and no copy could be kept (" +
					    error + "); left as it is";
				return r;
			}
		}
		const bool hadPassword = current.status == WsFileStatus::Ok && !needsPassword(current.json);
		const json ensured = ensureWebsocketConfig(current.json, newPassword);
		r.allowLan = websocketAllowLan(ensured);
		if (needsPassword(ensured)) {
			r.message = "no password could be made for obs-websocket (Windows' random generator failed); its "
				    "config.json is left as it is";
			return r;
		}
		r.generated = !hadPassword;
		if (current.status == WsFileStatus::Ok) {
			const auto isTrue = [&](const char *key) {
				const auto it = current.json.find(key);
				return it != current.json.end() && it->is_boolean() && it->get<bool>();
			};
			r.forcedServer = !isTrue("server_enabled");
			r.forcedAuth = !isTrue("auth_required");
		}
		if (current.status == WsFileStatus::Ok && ensured == current.json) {
			r.ok = true;
			r.message = "obs-websocket's config.json already has the server on with a password";
		} else {
			std::string error;
			if (!writeFileAtomically(file, dumpConfig(ensured), &error)) {
				r.generated = false;
				r.forcedServer = false;
				r.forcedAuth = false;
				r.message = "obs-websocket's config.json could not be written (" + error + ")";
				return r;
			}
			r.ok = true;
			r.written = true;
			r.message = std::string("obs-websocket's config.json: server and password on, ") +
				    (r.generated ? "a new password made" : "the password kept") +
				    (current.status == WsFileStatus::Corrupt ? " (the old file was not valid JSON; kept as "
									       "config.json.bad)"
									     : "");
		}
		r.message += r.allowLan ? "; other devices may connect" : "; 127.0.0.1 only";
	} catch (const std::exception &) {
		r = WsEnsureResult();
		r.message = "obs-websocket's config.json could not be handled (unexpected error); left as it is";
	}
	return r;
}

WsEnsureResult setWebsocketAllowLan(const fs::path &file, bool allow)
{
	WsEnsureResult r;
	try {
		WsFile current = readWebsocketConfig(file);
		if (current.status == WsFileStatus::Unreadable || current.status == WsFileStatus::Corrupt) {
			r.message = current.status == WsFileStatus::Unreadable
					    ? "The websocket settings file cannot be read right now."
					    : "The websocket settings file is not valid JSON.";
			return r;
		}
		const json next = withAllowLan(current.json, allow);
		r.allowLan = allow;
		if (current.status == WsFileStatus::Ok && next == current.json) {
			r.ok = true;
			return r;
		}
		std::string error;
		if (!writeFileAtomically(file, dumpConfig(next), &error)) {
			r.message = "The websocket settings file could not be saved (" + error + ").";
			return r;
		}
		r.ok = true;
		r.written = true;
	} catch (const std::exception &) {
		r = WsEnsureResult();
		r.message = "The websocket settings could not be saved (unexpected error).";
	}
	return r;
}

} // namespace cf
