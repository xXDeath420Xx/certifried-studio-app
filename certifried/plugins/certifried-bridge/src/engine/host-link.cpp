#include "engine/host-link.hpp"

#include <utility>
#include <vector>

namespace cf {

using nlohmann::json;

std::string jsonString(const json &object, const char *key, const std::string &fallback)
{
	try {
		if (object.is_object()) {
			const auto it = object.find(key);
			if (it != object.end() && it->is_string()) {
				return it->get<std::string>();
			}
		}
	} catch (...) {
	}
	return fallback;
}

EngineLogMessage parseEngineLog(const json &data)
{
	EngineLogMessage m;
	m.level = jsonString(data, "level", m.level);
	m.message = jsonString(data, "message");
	return m;
}

DialogError parseDialogError(const json &data)
{
	DialogError d;
	d.title = jsonString(data, "title", d.title);
	d.content = jsonString(data, "content");
	return d;
}

int parseReadyPort(const json &data)
{
	try {
		if (data.is_object()) {
			const auto it = data.find("httpPort");
			if (it != data.end() && it->is_number_integer()) {
				const auto port = it->get<long long>();
				if (port > 0 && port < 65536) {
					return static_cast<int>(port);
				}
			}
		}
	} catch (...) {
	}
	return 0;
}

std::shared_ptr<HostLink> HostLink::create(Write write, Handlers handlers)
{
	return std::shared_ptr<HostLink>(new HostLink(std::move(write), std::move(handlers)));
}

HostLink::HostLink(Write write, Handlers handlers) : write_(std::move(write)), handlers_(std::move(handlers)) {}

void HostLink::warn(const std::string &message) const
{
	if (handlers_.warning) {
		handlers_.warning(message);
	}
}

HostLink::Sent HostLink::sendJson(const json &message, const char *what)
{
	if (closed_) {
		return Sent::Closed;
	}
	std::string text;
	try {
		// Invalid UTF-8 in a string is replaced rather than thrown on.
		text = message.dump(-1, ' ', false, json::error_handler_t::replace);
	} catch (...) {
		warn(std::string("host link: a ") + what + " message could not be encoded");
		return Sent::Failed;
	}
	if (!Frame::fitsPayload(text.size())) {
		warn(std::string("host link: a ") + what + " message of " + std::to_string(text.size()) +
		     " bytes is over the frame limit; not sent");
		return Sent::TooLarge;
	}
	return write_(Frame::encode(Frame::kTypeJson, text)) ? Sent::Ok : Sent::Failed;
}

void HostLink::sendReply(const json &message)
{
	if (sendJson(message, "reply") == Sent::TooLarge) {
		const auto id = message.find("id");
		json err{{"id", id == message.end() ? json() : *id},
			 {"error", {{"message", "the answer is too large to send"}, {"code", "too_large"}}}};
		sendJson(err, "reply");
	}
}

bool HostLink::sendEvent(const std::string &event, const json &data)
{
	return sendJson(json{{"event", event}, {"data", data}}, event.c_str()) == Sent::Ok;
}

bool HostLink::request(const std::string &method, const json &params, Done done)
{
	if (closed_ || !done) {
		return false;
	}
	std::string id;
	{
		std::lock_guard<std::mutex> lock(pendingMutex_);
		if (pending_.size() >= kMaxPending) {
			warn("host link: too many requests to the engine are waiting; " + method + " not sent");
			return false;
		}
		id = "b" + std::to_string(nextId_++);
		pending_.emplace(id, std::move(done));
	}
	const json message{{"id", id}, {"method", method}, {"params", params.is_null() ? json::object() : params}};
	if (sendJson(message, method.c_str()) != Sent::Ok) {
		std::lock_guard<std::mutex> lock(pendingMutex_);
		pending_.erase(id);
		return false;
	}
	return true;
}

void HostLink::close()
{
	closed_ = true;
	std::map<std::string, Done> waiting;
	{
		std::lock_guard<std::mutex> lock(pendingMutex_);
		waiting.swap(pending_);
	}
	const json closedError{{"code", "link_closed"}, {"message", "studio-engine is not connected"}};
	for (auto &entry : waiting) {
		try {
			entry.second(false, closedError);
		} catch (...) {
		}
	}
}

bool HostLink::sendPcm(float level, const std::int16_t *samples)
{
	return !closed_ && write_(Frame::encodePcm(level, samples));
}

void HostLink::push(const char *data, std::size_t size)
{
	if (closed_ || decoder_.broken()) {
		return;
	}
	std::vector<Frame> frames;
	const bool ok = decoder_.push(data, size, frames);
	for (const auto &f : frames) {
		if (closed_) {
			return;
		}
		onFrame(f);
	}
	if (!ok && handlers_.protocolError) {
		handlers_.protocolError(decoder_.error());
	}
}

void HostLink::onFrame(const Frame &frame)
{
	if (frame.type == Frame::kTypeJson) {
		json message;
		try {
			message = json::parse(frame.payload);
		} catch (...) {
			warn("host link: a frame was not JSON");
			return;
		}
		onMessage(message);
	} else if (frame.type == Frame::kTypePcm) {
		warn("host link: the engine sent a PCM frame; ignored");
	} else {
		warn("host link: a frame of unknown type " + std::to_string(frame.type) + " was ignored");
	}
}

void HostLink::onMessage(const json &message)
{
	if (!message.is_object()) {
		warn("host link: a message was not an object");
		return;
	}
	const auto event = message.find("event");
	if (event != message.end() && event->is_string()) {
		if (handlers_.event) {
			const auto data = message.find("data");
			handlers_.event(event->get<std::string>(), data == message.end() ? json() : *data);
		}
		return;
	}
	const auto method = message.find("method");
	const auto id = message.find("id");
	if (method != message.end() && method->is_string() && id != message.end() && !id->is_null()) {
		std::weak_ptr<HostLink> weak = weak_from_this();
		Reply reply(*id, [weak](const json &body) {
			if (auto self = weak.lock()) {
				self->sendReply(body);
			}
		});
		const auto params = message.find("params");
		const json p = params == message.end() ? json() : *params;
		if (handlers_.request) {
			handlers_.request(method->get<std::string>(), p, reply);
		} else {
			reply.fail("unknown_method", "unknown method " + method->get<std::string>());
		}
		return;
	}
	// A reply to one of the bridge's own requests (Task 4.1): its id is one of ours ("b<n>"); anything else is ignored.
	if (id == message.end() || !id->is_string()) {
		return;
	}
	Done done;
	{
		std::lock_guard<std::mutex> lock(pendingMutex_);
		const auto it = pending_.find(id->get<std::string>());
		if (it == pending_.end()) {
			return;
		}
		done = std::move(it->second);
		pending_.erase(it);
	}
	const auto error = message.find("error");
	try {
		if (error != message.end() && !error->is_null()) {
			json e{{"code", "failed"}, {"message", "the engine refused"}};
			if (error->is_object()) {
				e["code"] = jsonString(*error, "code", "failed");
				e["message"] = jsonString(*error, "message", "the engine refused");
			}
			done(false, e);
		} else {
			const auto result = message.find("result");
			done(true, result == message.end() ? json() : *result);
		}
	} catch (...) {
		warn("host link: handling a reply failed");
	}
}

} // namespace cf
