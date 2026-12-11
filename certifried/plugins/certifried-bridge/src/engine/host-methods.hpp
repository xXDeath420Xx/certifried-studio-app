#pragma once

// The bridge's answers to studio-engine's requests, by method name (Task 2.6). Tasks 2.7-2.10 add the handlers.
//
// Every request gets exactly one reply: {id, result} or {id, error:{message, code}}.
//   - An unknown method answers error code 'unknown_method'.
//   - A handler that throws answers code 'failed'.
//   - A handler that drops its Reply without answering answers code 'no_reply' (when the last copy goes away),
//     so the engine is never left waiting.
// A handler answers when it ACCEPTS the work (sound.play, mic.start), not when the work is done: results that come
// later are bridge events (sound.ended, mic.state, ...).
//
// No libobs, no Windows: unit tested in tests/host-link-test.cpp.

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace cf {

class Reply {
public:
	// Sends one whole reply message ({id, result} or {id, error}). Must be safe to call from any thread.
	using Send = std::function<void(const nlohmann::json &message)>;

	Reply() = default; // answers nothing (for tests and for requests that need no answer)
	Reply(nlohmann::json id, Send send);

	// The first answer wins; later ones are ignored. Copies share one answer.
	void ok(nlohmann::json result = nullptr) const;
	void fail(const std::string &code, const std::string &message) const;
	bool answered() const;

private:
	struct State;
	std::shared_ptr<State> state_;
};

class HostMethods {
public:
	using Handler = std::function<void(const nlohmann::json &params, Reply reply)>;

	// Registers (or replaces) the handler for a method.
	void add(const std::string &method, Handler handler);
	bool has(const std::string &method) const;

	// Runs the handler on the calling thread. Returns false when no handler exists (the reply says 'unknown_method').
	bool dispatch(const std::string &method, const nlohmann::json &params, const Reply &reply) const;

private:
	mutable std::mutex mutex_;
	std::map<std::string, Handler> handlers_;
};

} // namespace cf
