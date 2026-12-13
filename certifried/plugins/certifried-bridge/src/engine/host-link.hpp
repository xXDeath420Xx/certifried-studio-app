#pragma once

// The bridge's side of the stdio link to one studio-engine process (Task 2.6), over frames (frame.hpp).
//
// JSON messages (Task 2.2, host-link.js):
//   engine -> bridge  requests {id, method, params}   -> Handlers::request, answered through the Reply
//                     events   {event, data}          -> Handlers::event   (engine.ready, engine.log, dialog.error)
//   bridge -> engine  replies  {id, result} | {id, error:{message, code}}
//                     events   {event, data}          (host.quit, sound.started, mic.state, hotkey.pressed, ...)
//                     requests {id: "b<n>", method, params} (Task 4.1: import.electron), answered by the engine's
//                              {id, result} | {id, error}
//                     PCM frames (type 0x02)          (the mic, Task 2.9)
// A frame with N = 0 or N > 1 MiB is a protocol error: Handlers::protocolError, and the link reads nothing more.
// A frame that is not JSON, PCM from the engine or an unknown type is ignored with a warning, as the engine does.
// Nothing larger than 1 MiB is ever written: a reply that big becomes error 'too_large', an event is dropped.
//
// No libobs, no Windows: the caller supplies `write` (thread-safe) and feeds the engine's stdout to push().
// Unit tested in tests/host-link-test.cpp.

#include "engine/frame.hpp"
#include "engine/host-methods.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace cf {

// Reading engine events. The engine is a separate program: every field is checked for its type, nothing here throws,
// and anything missing or of the wrong type falls back.
std::string jsonString(const nlohmann::json &object, const char *key, const std::string &fallback = std::string());

struct EngineLogMessage {
	std::string level = "info";
	std::string message;
};
EngineLogMessage parseEngineLog(const nlohmann::json &data); // engine.log {level, message}

struct DialogError {
	std::string title = "CertiFried Studio";
	std::string content;
};
DialogError parseDialogError(const nlohmann::json &data); // dialog.error {title, content}

int parseReadyPort(const nlohmann::json &data); // engine.ready {httpPort}: 1-65535, else 0

class HostLink : public std::enable_shared_from_this<HostLink> {
public:
	// Writes one whole frame to the engine's stdin; returns false when it was not queued. Called from any thread.
	using Write = std::function<bool(std::string frame)>;

	struct Handlers {
		std::function<void(const std::string &method, const nlohmann::json &params, Reply reply)> request;
		std::function<void(const std::string &event, const nlohmann::json &data)> event;
		std::function<void(const std::string &code)> protocolError;
		std::function<void(const std::string &message)> warning; // never contains message contents
	};

	static std::shared_ptr<HostLink> create(Write write, Handlers handlers);

	// Bytes from the engine's stdout. Call from one thread only (the reader). Handlers run on that thread.
	void push(const char *data, std::size_t size);

	bool sendEvent(const std::string &event, const nlohmann::json &data = nullptr);
	bool sendPcm(float level, const std::int16_t *samples);

	// Task 4.1: a request to the engine. `done(ok, value)` runs exactly once: with the reply's result (ok) or with its
	// error as {code, message} (not ok; an error that is not such an object becomes {code: "failed"}), on the reader
	// thread; or from close() with {code: "link_closed"}. False (and `done` never runs) when the link is closed, the
	// message could not be written, or kMaxPending requests are already waiting. Callers bound their own wait.
	using Done = std::function<void(bool ok, const nlohmann::json &value)>;
	static constexpr std::size_t kMaxPending = 16;
	bool request(const std::string &method, const nlohmann::json &params, Done done);

	// After close() nothing more is written or delivered (replies to this engine's requests are dropped), and every
	// request still waiting is answered with link_closed (outside any lock).
	void close();
	bool closed() const { return closed_; }

private:
	HostLink(Write write, Handlers handlers);

	enum class Sent { Ok, Closed, TooLarge, Failed };
	Sent sendJson(const nlohmann::json &message, const char *what);
	void sendReply(const nlohmann::json &message);
	void onFrame(const Frame &frame);
	void onMessage(const nlohmann::json &message);
	void warn(const std::string &message) const;

	Write write_;
	Handlers handlers_;
	FrameDecoder decoder_;
	std::atomic<bool> closed_{false};
	std::mutex pendingMutex_; // guards pending_ and nextId_; never held while a Done runs
	std::map<std::string, Done> pending_;
	std::uint64_t nextId_ = 1;
};

} // namespace cf
