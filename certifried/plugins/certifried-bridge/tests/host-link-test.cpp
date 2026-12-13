#include "check.hpp"
#include "engine/frame.hpp"
#include "engine/host-link.hpp"
#include "engine/host-methods.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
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

	// Engine events with fields of the wrong type never throw; missing or wrong fields fall back.
	{
		const std::vector<json> bad{nullptr,
					    json(5),
					    json("text"),
					    json::array({1, 2}),
					    json::object(),
					    json{{"level", nullptr}, {"message", 7}},
					    json{{"level", 3}, {"message", nullptr}},
					    json{{"level", json::array()}, {"message", json::object()}},
					    json{{"title", 1}, {"content", false}},
					    json{{"title", nullptr}, {"content", json::array({"x"})}},
					    json{{"httpPort", "51234"}},
					    json{{"httpPort", -1}},
					    json{{"httpPort", 70000}},
					    json{{"httpPort", 1e12}},
					    json{{"httpPort", 5.5}}};
		bool threw = false;
		for (const auto &d : bad) {
			try {
				const auto log = cf::parseEngineLog(d);
				const auto dlg = cf::parseDialogError(d);
				const int port = cf::parseReadyPort(d);
				CHECK(log.level == "info");
				CHECK(log.message.empty());
				CHECK(dlg.title == "CertiFried Studio");
				CHECK(dlg.content.empty());
				CHECK(port == 0);
				CHECK(cf::jsonString(d, "level", "fb") == "fb");
			} catch (...) {
				threw = true;
			}
		}
		CHECK(!threw);
		const auto log = cf::parseEngineLog(json{{"level", "warn"}, {"message", "hi"}});
		CHECK(log.level == "warn" && log.message == "hi");
		const auto dlg = cf::parseDialogError(json{{"title", "T"}, {"content", "C"}});
		CHECK(dlg.title == "T" && dlg.content == "C");
		CHECK(cf::parseReadyPort(json{{"httpPort", 51234}}) == 51234);
		CHECK(cf::parseReadyPort(json{{"httpPort", 65535}}) == 65535);

		// Through a link: malformed engine.log / dialog.error / engine.ready reach the handler, which parses safely.
		bool handlerThrew = false;
		HostLink::Handlers hh;
		hh.event = [&handlerThrew](const std::string &name, const json &data) {
			try {
				if (name == "engine.log") {
					cf::parseEngineLog(data);
				} else if (name == "dialog.error") {
					cf::parseDialogError(data);
				} else {
					cf::parseReadyPort(data);
				}
			} catch (...) {
				handlerThrew = true;
			}
		};
		auto l = HostLink::create([](std::string) { return true; }, hh);
		for (const char *name : {"engine.log", "dialog.error", "engine.ready"}) {
			for (const auto &d : bad) {
				const std::string f = jsonFrame({{"event", name}, {"data", d}});
				l->push(f.data(), f.size());
			}
		}
		CHECK(!handlerThrew);
	}

	// A late reply racing the link's teardown (fix round 1, issue 3). The write function owns what it writes to (here a
	// shared_ptr to the sink, as the supervisor's lambda owns its shared_ptr<PipeWriter>): the sink stays alive while any
	// write runs, even after the owner closed the link and dropped its own references. Replies answered on several
	// threads while the link is closed and released must never write to a destroyed sink.
	{
		struct Sink {
			std::atomic<bool> destroyed{false};
			std::atomic<int> writes{0};
			std::atomic<bool> *destroyedFlag = nullptr;
			~Sink()
			{
				destroyed = true;
				if (destroyedFlag) {
					*destroyedFlag = true;
				}
			}
		};
		std::atomic<bool> sinkGone{false};
		std::atomic<bool> wroteToDeadSink{false};
		for (int round = 0; round < 50; ++round) {
			auto sink = std::make_shared<Sink>();
			sink->destroyedFlag = &sinkGone;
			std::vector<Reply> replies;
			HostLink::Handlers hs;
			hs.request = [&replies](const std::string &, const json &, Reply r) {
				replies.push_back(r);
			};
			auto link = HostLink::create(
				[sink, &wroteToDeadSink](std::string) {
					if (sink->destroyed) {
						wroteToDeadSink = true;
					}
					std::this_thread::yield();
					++sink->writes;
					return true;
				},
				hs);
			for (int i = 0; i < 40; ++i) {
				const std::string f = jsonFrame({{"id", i}, {"method", "m"}});
				link->push(f.data(), f.size());
			}
			std::atomic<bool> go{false};
			std::vector<std::thread> threads;
			for (int t = 0; t < 4; ++t) {
				threads.emplace_back([&replies, &go, t] {
					while (!go) {
						std::this_thread::yield();
					}
					for (std::size_t i = t; i < replies.size(); i += 4) {
						replies[i].ok(static_cast<int>(i));
					}
				});
			}
			go = true;
			link->close();
			link.reset();
			sink.reset();
			for (auto &th : threads) {
				th.join();
			}
			replies.clear();
		}
		CHECK(!wroteToDeadSink);
		CHECK(sinkGone); // every sink was released in the end
	}

	// Task 4.1: the bridge's own requests to the engine (import.electron). Ids are strings "b<n>", never the engine's
	// numeric ones; each request is answered once, by its reply or by close().
	{
		Wire wire;
		HostLink::Handlers hs;
		int engineRequests = 0;
		hs.request = [&engineRequests](const std::string &, const json &, Reply r) {
			++engineRequests;
			r.ok(json::object());
		};
		auto link = HostLink::create(
			[&wire](std::string f) {
				wire.frames.push_back(std::move(f));
				return wire.accept;
			},
			hs);
		int calls = 0;
		bool gotOk = false;
		json gotValue;
		CHECK(link->request("import.electron", json::object(), [&](bool ok, const json &value) {
			++calls;
			gotOk = ok;
			gotValue = value;
		}));
		auto sent = wire.messages();
		CHECK(sent.size() == 1);
		CHECK(sent.back()["method"] == "import.electron");
		CHECK(sent.back()["id"].is_string() && sent.back()["id"].get<std::string>().rfind("b", 0) == 0);
		CHECK(sent.back()["params"].is_object());
		const json id = sent.back()["id"];
		// Another id, or a numeric one, is not this request's answer.
		std::string f = jsonFrame({{"id", "b999"}, {"result", 1}});
		link->push(f.data(), f.size());
		f = jsonFrame({{"id", 1}, {"result", 1}});
		link->push(f.data(), f.size());
		CHECK(calls == 0);
		f = jsonFrame({{"id", id}, {"result", {{"state", "done"}}}});
		link->push(f.data(), f.size());
		CHECK(calls == 1 && gotOk && gotValue["state"] == "done");
		// A second reply with the same id is ignored.
		link->push(f.data(), f.size());
		CHECK(calls == 1);

		// An error reply: not ok, with the error's code and message (type-checked).
		calls = 0;
		CHECK(link->request("import.electron", nullptr, [&](bool ok, const json &value) {
			++calls;
			gotOk = ok;
			gotValue = value;
		}));
		sent = wire.messages();
		CHECK(sent.back()["params"].is_object()); // null params go out as {}
		f = jsonFrame({{"id", sent.back()["id"]}, {"error", {{"code", "unknown_method"}, {"message", "unknown method"}}}});
		link->push(f.data(), f.size());
		CHECK(calls == 1 && !gotOk && gotValue["code"] == "unknown_method");
		calls = 0;
		CHECK(link->request("x", json::object(), [&](bool ok, const json &value) {
			++calls;
			gotOk = ok;
			gotValue = value;
		}));
		sent = wire.messages();
		f = jsonFrame({{"id", sent.back()["id"]}, {"error", 5}});
		link->push(f.data(), f.size());
		CHECK(calls == 1 && !gotOk && gotValue["code"] == "failed");

		// The engine's own requests still reach the handler.
		f = jsonFrame({{"id", 7}, {"method", "echo"}});
		link->push(f.data(), f.size());
		CHECK(engineRequests == 1);

		// At most kMaxPending wait at once; close() answers every one with link_closed; afterwards nothing is sent.
		int closed = 0;
		for (std::size_t i = 0; i < HostLink::kMaxPending; ++i) {
			CHECK(link->request("slow", json::object(), [&closed](bool ok, const json &value) {
				if (!ok && value.value("code", "") == "link_closed") {
					++closed;
				}
			}));
		}
		CHECK(!link->request("slow", json::object(), [](bool, const json &) {}));
		link->close();
		CHECK(closed == static_cast<int>(HostLink::kMaxPending));
		const std::size_t before = wire.frames.size();
		CHECK(!link->request("late", json::object(), [](bool, const json &) {}));
		CHECK(wire.frames.size() == before);

		// A request that cannot be written is not left waiting.
		Wire refusing;
		refusing.accept = false;
		auto link2 = HostLink::create(
			[&refusing](std::string f2) {
				refusing.frames.push_back(std::move(f2));
				return refusing.accept;
			},
			HostLink::Handlers{});
		int called = 0;
		CHECK(!link2->request("x", json::object(), [&called](bool, const json &) { ++called; }));
		CHECK(called == 0);
	}

	return CHECK_RESULT();
}
