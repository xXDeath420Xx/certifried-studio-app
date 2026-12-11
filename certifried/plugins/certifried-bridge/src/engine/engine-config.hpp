#pragma once

// Pure pieces of studio-engine start-up (Task 2.6): the handshake line, the OBS connection from obs-websocket's
// config.json, the token's shape, and the engine log's line handling (lines carrying a secret are refused before
// they are written). No libobs, no Windows: unit tested in tests/engine-config-test.cpp.

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace cf {

struct ObsConnection {
	int port = 0;         // 0: unknown (the engine then keeps its saved port)
	std::string password; // may be empty until Task 2.11
};

// plugin_config/obs-websocket/config.json: server_port and server_password. Anything missing or malformed gives
// port 0 / an empty password; never throws.
ObsConnection obsFromWebsocketConfig(std::string_view jsonText);

struct Handshake {
	std::string userData;      // UTF-8, absolute: <config root>\studio
	std::string resourcesPath; // UTF-8: <app>\studio-engine
	std::string appVersion;
	std::string hostExe; // UTF-8: the app's exe
	ObsConnection obs;
	std::string token;
};

// The engine's first stdin line: {v:1, userData, resourcesPath, appVersion, hostExe, obs:{port, password}, token,
// httpPort:0} as one line of JSON, ending in '\n'. obs.port is null when unknown.
std::string handshakeLine(const Handshake &h);

// The engine's token rule (renderer-server.js TOKEN_RE): /^[A-Za-z0-9_-]{16,256}$/.
bool tokenShapeOk(std::string_view token);
// Lower-case hex of `size` bytes.
std::string toHex(const unsigned char *bytes, std::size_t size);

// True when `text` contains any non-empty secret. A log line or engine.log message that does is never written.
bool mentionsSecret(std::string_view text, const std::vector<std::string> &secrets);

// "studio-engine-YYYY-MM-DD.log"
std::string engineLogFileName(int year, int month, int day);

// Splits the engine's stderr into lines ('\n'; a trailing '\r' is dropped). A line longer than maxLine is dropped
// whole and reported with tooLong = true, so no part of a long line (which could hold a secret) is ever written.
class LineSplitter {
public:
	using Sink = std::function<void(std::string_view line, bool tooLong)>;

	explicit LineSplitter(std::size_t maxLine = 16 * 1024) : maxLine_(maxLine) {}

	void push(const char *data, std::size_t size, const Sink &sink);
	// The input ended: hands over a last line without '\n', if any.
	void finish(const Sink &sink);

private:
	std::size_t maxLine_;
	std::string line_;
	bool skipping_ = false; // inside a line that is already too long
};

} // namespace cf
