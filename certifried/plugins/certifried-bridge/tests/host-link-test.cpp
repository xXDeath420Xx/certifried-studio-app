#include "check.hpp"
#include "engine/frame.hpp"
#include "engine/host-link.hpp"
#include "engine/host-methods.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using nlohmann::json;
using cf::Frame;
using cf::FrameDecoder;
using cf::HostLink;
using cf::HostMethods;
using cf::Reply;

namespace {

struct Wire {
	std::vector<std::string> frames;
	bool accept = true;

	// The JSON messages written so far, decoded.
	std::vector<json> messages() const
	{
		std::vector<json> out;
		for (const auto &f : frames) {
			FrameDecoder d;
			std::vector<Frame> got;
			d.push(f, got);
			for (const auto &g : got) {
				if (g.type == Frame::kTypeJson) {
					out.push_back(json::parse(g.payload));
				}
			}
		}
		return out;
	}
};

std::string jsonFrame(const json &j)
{
	return Frame::encode(Frame::kTypeJson, j.dump());
}

} // namespace

int main()
{
	HostMethods methods;
	methods.add("echo", [](const json &params, Reply reply) { reply.ok(params); });
	methods.add("refuse", [](const json &, Reply reply) { reply.fail("in_use", "that shortcut is taken"); });
	methods.add("throws", [](const json &, Reply) { throw std::runtime_error("boom"); });
	methods.add("forgets", [](const json &, Reply) {});
	methods.add("twice", [](const json &, Reply reply) {
		reply.ok(json{{"n", 1}});
		reply.ok(json{{"n", 2}});
		reply.fail("late", "too late");
	});
	std::vector<Reply> kept; // answered later, as sound.play / dialogs will
	methods.add("later", [&kept](const json &, Reply reply) { kept.push_back(reply); });

	Wire wire;
	std::vector<std::pair<std::string, json>> events;
	std::vector<std::string> protocolErrors;
	std::vector<std::string> warnings;

	HostLink::Handlers h;
	h.request = [&methods](const std::string &method, const json &params, Reply reply) {
		methods.dispatch(method, params, reply);
	};
	h.event = [&events](const std::string &name, const json &data) {
		events.emplace_back(name, data);
	};
	h.protocolError = [&protocolErrors](const std::string &code) {
		protocolErrors.push_back(code);
	};
	h.warning = [&warnings](const std::string &m) {
		warnings.push_back(m);
	};
	auto link = HostLink::create(
		[&wire](std::string frame) {
			if (!wire.accept) {
				return false;
			}
			wire.frames.push_back(std::move(frame));
			return true;
		},
		h);

	auto feed = [&link](const std::string &bytes) {
		link->push(bytes.data(), bytes.size());
	};

	// Events from the engine.
	feed(jsonFrame({{"event", "engine.ready"}, {"data", {{"httpPort", 51234}}}}));
	feed(jsonFrame({{"event", "engine.log"}, {"data", {{"level", "info"}, {"message", "hello"}}}}));
	feed(jsonFrame({{"event", "dialog.error"}, {"data", {{"title", "T"}, {"content", "C"}}}}));
	feed(jsonFrame({{"event", "no.data"}}));
	CHECK(events.size() == 4);
	CHECK(events[0].first == "engine.ready" && events[0].second["httpPort"] == 51234);
	CHECK(events[2].first == "dialog.error" && events[2].second["content"] == "C");
	CHECK(events[3].second.is_null());
	CHECK(wire.frames.empty()); // events get no reply

	// Every request gets exactly one reply, with the engine's id echoed back.
	feed(jsonFrame({{"id", 1}, {"method", "echo"}, {"params", {{"a", 1}}}}));
	feed(jsonFrame({{"id", 2}, {"method", "tray.set"}, {"params", {{"items", json::array()}}}}));
	feed(jsonFrame({{"id", 3}, {"method", "refuse"}, {"params", nullptr}}));
	feed(jsonFrame({{"id", 4}, {"method", "throws"}, {"params", nullptr}}));
	feed(jsonFrame({{"id", 5}, {"method", "forgets"}, {"params", nullptr}}));
	feed(jsonFrame({{"id", 6}, {"method", "twice"}, {"params", nullptr}}));
	feed(jsonFrame({{"id", 7}, {"method", "later"}, {"params", nullptr}}));
	feed(jsonFrame({{"id", 8}, {"method", "echo"}})); // no params: handler gets null
	{
		const auto m = wire.messages();
		CHECK(m.size() == 7); // 7 has not answered yet
		CHECK(m[0] == json({{"id", 1}, {"result", {{"a", 1}}}}));
		CHECK(m[1]["id"] == 2 && m[1]["error"]["code"] == "unknown_method");
		CHECK(m[1]["error"]["message"] == "unknown method tray.set");
		CHECK(m[2] ==
		      json({{"id", 3}, {"error", {{"code", "in_use"}, {"message", "that shortcut is taken"}}}}));
		CHECK(m[3]["id"] == 4 && m[3]["error"]["code"] == "failed");
		CHECK(m[4]["id"] == 5 && m[4]["error"]["code"] == "no_reply");
		CHECK(m[5] == json({{"id", 6}, {"result", {{"n", 1}}}}));
		CHECK(m[6] == json({{"id", 8}, {"result", nullptr}}));
	}
	CHECK(kept.size() == 1 && !kept[0].answered());
	kept[0].ok(json{{"accepted", true}});
	CHECK(kept[0].answered());
	CHECK(wire.messages().back() == json({{"id", 7}, {"result", {{"accepted", true}}}}));
	kept.clear(); // dropping an answered reply sends nothing more
	CHECK(wire.messages().size() == 8);

	// Ids are echoed as given (the engine uses numbers; a string works too).
	feed(jsonFrame({{"id", "x9"}, {"method", "echo"}, {"params", 1}}));
	CHECK(wire.messages().back() == json({{"id", "x9"}, {"result", 1}}));

	// Not requests and not events: ignored, no reply. A request without an id gets none either.
	const auto before = wire.frames.size();
	feed(jsonFrame({{"id", 10}, {"result", true}}));      // a reply: the bridge sends no requests
	feed(jsonFrame({{"method", "echo"}, {"params", 1}})); // no id
	feed(jsonFrame({{"id", nullptr}, {"method", "echo"}}));
	feed(jsonFrame(json::array({1, 2})));
	feed(Frame::encode(Frame::kTypeJson, "not json{"));
	feed(Frame::encode(0x07, "??"));
	std::vector<std::int16_t> zeros(Frame::kPcmSamples, 0);
	feed(Frame::encodePcm(0.0f, zeros.data())); // PCM goes the other way only
	CHECK(wire.frames.size() == before);
	CHECK(protocolErrors.empty());
	CHECK(warnings.size() >= 3);

	// Bridge events and PCM to the engine.
	CHECK(link->sendEvent("host.quit"));
	CHECK(wire.messages().back() == json({{"event", "host.quit"}, {"data", nullptr}}));
	CHECK(link->sendEvent("hotkey.pressed", {{"id", "h1"}}));
	CHECK(wire.messages().back() == json({{"event", "hotkey.pressed"}, {"data", {{"id", "h1"}}}}));
	std::vector<std::int16_t> samples(Frame::kPcmSamples, 3);
	CHECK(link->sendPcm(0.5f, samples.data()));
	CHECK(wire.frames.back() == Frame::encodePcm(0.5f, samples.data()));

	// Nothing over 1 MiB is written: a reply that big becomes 'too_large'; an event is dropped.
	const std::string big(Frame::kMaxFrame, 'x');
	methods.add("big", [&big](const json &, Reply reply) { reply.ok(big); });
	feed(jsonFrame({{"id", 11}, {"method", "big"}}));
	CHECK(wire.messages().back() ==
	      json({{"id", 11}, {"error", {{"code", "too_large"}, {"message", "the answer is too large to send"}}}}));
	CHECK(!link->sendEvent("x", big));
	for (const auto &f : wire.frames) {
		CHECK(f.size() <= 4 + Frame::kMaxFrame);
	}

	// A bad frame length is a protocol error: reported once, and nothing after it is read.
	const std::string bad("\x00\x00\x00\x00", 4);
	feed(bad + jsonFrame({{"event", "engine.ready"}, {"data", nullptr}}));
	CHECK(protocolErrors.size() == 1 && protocolErrors[0] == "bad_frame_length");
	const auto eventsBefore = events.size();
	feed(jsonFrame({{"event", "engine.ready"}, {"data", nullptr}}));
	CHECK(events.size() == eventsBefore);
	CHECK(protocolErrors.size() == 1);

	// A closed link writes nothing, and a late answer to its request is dropped.
	{
		Wire w2;
		std::vector<Reply> pending;
		HostLink::Handlers h2;
		h2.request = [&pending](const std::string &, const json &, Reply r) {
			pending.push_back(r);
		};
		auto l2 = HostLink::create(
			[&w2](std::string f) {
				w2.frames.push_back(std::move(f));
				return true;
			},
			h2);
		const std::string req = jsonFrame({{"id", 1}, {"method", "anything"}});
		l2->push(req.data(), req.size());
		l2->close();
		CHECK(l2->closed());
		pending.at(0).ok(true);
		CHECK(!l2->sendEvent("host.quit"));
		CHECK(w2.frames.empty());
		pending.clear();
		CHECK(w2.frames.empty());
	}

	// A reply that outlives its link does nothing.
	{
		std::vector<Reply> pending;
		{
			HostLink::Handlers h3;
			h3.request = [&pending](const std::string &, const json &, Reply r) {
				pending.push_back(r);
			};
			auto l3 = HostLink::create([](std::string) { return true; }, h3);
			const std::string req = jsonFrame({{"id", 1}, {"method", "m"}});
			l3->push(req.data(), req.size());
		}
		pending.at(0).ok(1); // no crash
		CHECK(pending.at(0).answered());
	}

	// HostMethods by itself.
	{
		HostMethods hm;
		CHECK(!hm.has("x"));
		CHECK(!hm.dispatch("x", nullptr, Reply()));
		hm.add("x", [](const json &, Reply r) { r.ok(); });
		CHECK(hm.has("x"));
		CHECK(hm.dispatch("x", nullptr, Reply()));
	}

	return CHECK_RESULT();
}
