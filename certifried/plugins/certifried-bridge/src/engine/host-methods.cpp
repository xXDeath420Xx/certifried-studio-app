#include "engine/host-methods.hpp"

#include <atomic>
#include <exception>
#include <utility>

namespace cf {

using nlohmann::json;

struct Reply::State {
	json id;
	Send send;
	std::atomic<bool> answered{false};

	State(json i, Send s) : id(std::move(i)), send(std::move(s)) {}

	bool claim() { return !answered.exchange(true); }

	void answer(json body)
	{
		body["id"] = id;
		if (send) {
			send(body);
		}
	}

	// The last copy of an unanswered Reply: the engine must not be left waiting.
	~State()
	{
		if (claim()) {
			try {
				answer(json{{"error", {{"message", "the app did not answer"}, {"code", "no_reply"}}}});
			} catch (...) {
			}
		}
	}
};

Reply::Reply(json id, Send send) : state_(std::make_shared<State>(std::move(id), std::move(send))) {}

void Reply::ok(json result) const
{
	if (state_ && state_->claim()) {
		state_->answer(json{{"result", std::move(result)}});
	}
}

void Reply::fail(const std::string &code, const std::string &message) const
{
	if (state_ && state_->claim()) {
		state_->answer(json{{"error", {{"message", message}, {"code", code}}}});
	}
}

bool Reply::answered() const
{
	return state_ && state_->answered.load();
}

void HostMethods::add(const std::string &method, Handler handler)
{
	std::lock_guard<std::mutex> lock(mutex_);
	handlers_[method] = std::move(handler);
}

bool HostMethods::has(const std::string &method) const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return handlers_.count(method) != 0;
}

bool HostMethods::dispatch(const std::string &method, const json &params, const Reply &reply) const
{
	Handler handler;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		const auto it = handlers_.find(method);
		if (it != handlers_.end()) {
			handler = it->second;
		}
	}
	if (!handler) {
		reply.fail("unknown_method", "unknown method " + method);
		return false;
	}
	try {
		handler(params, reply);
	} catch (const std::exception &e) {
		reply.fail("failed", e.what());
	} catch (...) {
		reply.fail("failed", "failed");
	}
	return true;
}

} // namespace cf
