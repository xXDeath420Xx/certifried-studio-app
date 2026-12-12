#pragma once

// obs-websocket's own settings file, plugin_config/obs-websocket/config.json (Task 2.11). The bridge makes sure, in
// its obs_module_load, that the server is on and asks for a password, and keeps the person's own port and password.
// obs-websocket is a core module and loads before the bridge, so rule W02 makes it read the file again at its
// obs_module_post_load, right before it starts the server. Rule W01 makes the server listen on 127.0.0.1 only, unless
// the file has "cf_allow_lan": true (Tools > CertiFried Studio > Allow other devices to control the app).
//
// No libobs: unit tested in tests/ws-config-test.cpp. The password is never logged and never in a message.

#include <nlohmann/json.hpp>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>

namespace cf {

constexpr std::size_t kWsPasswordLength = 24;
// A config.json larger than this is not ours to rewrite (left alone, "unreadable").
constexpr std::size_t kWsConfigMaxBytes = 1024 * 1024;

// 24 characters from [A-Za-z0-9], uniformly, from BCryptGenRandom. Empty when Windows' generator fails.
std::string newWebsocketPassword();
// Exactly kWsPasswordLength characters from [A-Za-z0-9].
bool websocketPasswordShapeOk(const std::string &password);

// The config with "server_enabled": true and "auth_required": true, and a new password from `newPassword` when
// "server_password" is missing, not a string or empty. Every other key is kept as it is ("server_port", "first_load",
// "alerts_enabled", "cf_allow_lan" and anything unknown). Anything that is not an object counts as {}. If a password
// is needed and `newPassword` gives one of the wrong shape, the input comes back unchanged (as an object): a server
// that asks for an empty password would let anyone in.
nlohmann::json ensureWebsocketConfig(const nlohmann::json &config,
				     const std::function<std::string()> &newPassword = newWebsocketPassword);

// True only for "cf_allow_lan": true.
bool websocketAllowLan(const nlohmann::json &config);
// The config (an object; anything else counts as {}) with "cf_allow_lan" set.
nlohmann::json withAllowLan(const nlohmann::json &config, bool allow);

enum class WsFileStatus {
	Ok,         // read and parsed: an object
	Absent,     // no such file (or folder)
	Unreadable, // it exists but cannot be read right now (locked, no access, too large): never rewritten
	Corrupt,    // read, but not a JSON object
};

struct WsFile {
	WsFileStatus status = WsFileStatus::Absent;
	nlohmann::json json = nlohmann::json::object(); // the object when Ok, {} otherwise
	std::string bytes;                              // what was read (Ok and Corrupt)
};

WsFile readWebsocketConfig(const std::filesystem::path &file);

// Writes `bytes` to <file>.cf-tmp, flushes it to disk and moves it over `file` (MoveFileExW, replace, write-through),
// so a reader sees either the old file or the new one. Retries the move a few times (a virus scanner may hold the
// file for a moment); never leaves the .cf-tmp file behind. `error` gets a short reason (no file contents).
bool writeFileAtomically(const std::filesystem::path &file, const std::string &bytes, std::string *error = nullptr);

struct WsEnsureResult {
	bool ok = false;        // the file now has the server on with a password (or already had)
	bool written = false;   // the file was (re)written
	bool generated = false; // a new password was made
	bool allowLan = false;  // "cf_allow_lan": true in the file
	// The file was there and had the server or auth not on (turned off in obs-websocket's settings, or obs-websocket's
	// own first-run file, which has the server off): turned back on. The bridge logs one line for it.
	bool forcedServer = false;
	bool forcedAuth = false;
	std::string message;    // for the log; never the password
};

// The bridge's start-up step: read, ensure, write only when something changed. A corrupt file is kept as
// <file>.bad first, then replaced. An unreadable file is left alone (tried again at the next start).
WsEnsureResult ensureWebsocketConfigFile(const std::filesystem::path &file,
					 const std::function<std::string()> &newPassword = newWebsocketPassword);

// The Tools menu checkbox: sets "cf_allow_lan" and keeps everything else. Refuses (ok = false) when the file is
// unreadable or corrupt, so the person's settings are never lost by a click.
WsEnsureResult setWebsocketAllowLan(const std::filesystem::path &file, bool allow);

} // namespace cf
