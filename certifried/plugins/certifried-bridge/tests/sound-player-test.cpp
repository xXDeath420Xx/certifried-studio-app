// The sound player (audio/sound-player.hpp) and decoder (audio/sound-decoder.hpp) with a fake Windows output and fake
// endpoints, against a small loopback HTTP server in this process that answers like studio-engine's page server
// (GET /auth?t= -> 302 + cf_t_<port> session cookie; GET /sounds/<name> needs that cookie). Real FFmpeg, real WinHTTP;
// no audio device, no libobs.

#include "check.hpp"
#include "audio/sound-decoder.hpp"
#include "audio/sound-player.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <audioclient.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <new>
#include <mutex>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using nlohmann::json;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {

constexpr double kPi = 3.14159265358979323846;
const std::string kToken = "test-token-0123456789abcdef";

// ── WAV files ──
void put16(std::vector<unsigned char> &b, unsigned v)
{
	b.push_back((unsigned char)(v & 0xff));
	b.push_back((unsigned char)((v >> 8) & 0xff));
}
void put32(std::vector<unsigned char> &b, unsigned long v)
{
	put16(b, (unsigned)(v & 0xffff));
	put16(b, (unsigned)((v >> 16) & 0xffff));
}

// A PCM WAV: `frames` frames of a 440 Hz sine at 0.5 (16-bit) or a ramp (8-bit). blockAlign 0 = the right one.
std::vector<unsigned char> wav(unsigned rate, unsigned channels, unsigned bits, std::size_t frames,
			       unsigned blockAlign = 0)
{
	const unsigned align = blockAlign ? blockAlign : channels * bits / 8;
	const std::size_t data = frames * channels * bits / 8;
	std::vector<unsigned char> b;
	b.insert(b.end(), {'R', 'I', 'F', 'F'});
	put32(b, (unsigned long)(36 + data));
	b.insert(b.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
	put32(b, 16);
	put16(b, 1);
	put16(b, channels);
	put32(b, rate);
	put32(b, (unsigned long)rate * align);
	put16(b, align);
	put16(b, bits);
	b.insert(b.end(), {'d', 'a', 't', 'a'});
	put32(b, (unsigned long)data);
	for (std::size_t i = 0; i < frames; ++i) {
		const double v = 0.5 * std::sin(2 * kPi * 440.0 * (double)i / (rate ? rate : 1));
		for (unsigned c = 0; c < channels; ++c) {
			if (bits == 16) {
				put16(b, (unsigned)(short)(v * 32767));
			} else {
				b.push_back((unsigned char)(128 + v * 100));
			}
		}
	}
	return b;
}

// ── a page server like studio-engine's ──
class TestServer {
public:
	std::map<std::string, std::vector<unsigned char>> files;
	std::set<std::string> noLength;                 // answered without Content-Length (Connection: close)
	std::map<std::string, std::size_t> claimLength; // a Content-Length that is not the body's

	bool start()
	{
		WSADATA wsa;
		if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
			return false;
		}
		listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		sockaddr_in a{};
		a.sin_family = AF_INET;
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (bind(listener_, (sockaddr *)&a, sizeof(a)) != 0 || listen(listener_, 32) != 0) {
			return false;
		}
		int len = sizeof(a);
		getsockname(listener_, (sockaddr *)&a, &len);
		port = ntohs(a.sin_port);
		thread_ = std::thread([this] { loop(); });
		return true;
	}
	void stop()
	{
		stop_ = true;
		closesocket(listener_);
		if (thread_.joinable()) {
			thread_.join();
		}
		for (auto &t : workers_) {
			t.join();
		}
	}
	// Every session the bridge holds is forgotten (as the engine's 16-session cap does).
	void evict()
	{
		std::lock_guard<std::mutex> l(m_);
		session_ = "evicted-" + std::to_string(++evictions_);
	}
	int auths()
	{
		std::lock_guard<std::mutex> l(m_);
		return auths_;
	}
	int port = 0;

private:
	void loop()
	{
		while (!stop_) {
			SOCKET c = accept(listener_, nullptr, nullptr);
			if (c == INVALID_SOCKET) {
				continue;
			}
			std::lock_guard<std::mutex> l(m_);
			workers_.emplace_back([this, c] { handle(c); });
		}
	}
	static void sendAll(SOCKET c, const char *p, std::size_t n)
	{
		while (n) {
			const int k = send(c, p, (int)std::min<std::size_t>(n, 65536), 0);
			if (k <= 0) {
				return;
			}
			p += k;
			n -= (std::size_t)k;
		}
	}
	void handle(SOCKET c)
	{
		std::string req;
		char buf[4096];
		while (req.find("\r\n\r\n") == std::string::npos && req.size() < 16384) {
			const int k = recv(c, buf, sizeof(buf), 0);
			if (k <= 0) {
				break;
			}
			req.append(buf, (std::size_t)k);
		}
		const std::size_t sp = req.find(' '), sp2 = req.find(' ', sp + 1);
		const std::string path = sp == std::string::npos ? "" : req.substr(sp + 1, sp2 - sp - 1);
		std::string cookie;
		const std::size_t ck = req.find("\r\nCookie: ");
		if (ck != std::string::npos) {
			cookie = req.substr(ck + 10, req.find("\r\n", ck + 10) - ck - 10);
		}
		std::string head;
		const std::vector<unsigned char> *body = nullptr;
		std::size_t length = 0;
		bool sendLength = true;
		{
			std::lock_guard<std::mutex> l(m_);
			const std::string name = "cf_t_" + std::to_string(port);
			if (path == "/auth?t=" + kToken) {
				++auths_;
				char hex[65];
				std::mt19937_64 rng(std::random_device{}());
				for (int i = 0; i < 64; i += 16) {
					std::snprintf(hex + i, 17, "%016llx", (unsigned long long)rng());
				}
				session_ = hex;
				head = "HTTP/1.1 302 Found\r\nLocation: /index.html\r\nSet-Cookie: " + name + "=" +
				       session_ +
				       "; HttpOnly; SameSite=Strict; Path=/\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
			} else if (path.rfind("/sounds/", 0) == 0 && cookie != name + "=" + session_) {
				head = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
			} else if (path.rfind("/sounds/", 0) == 0 && files.count(path.substr(8))) {
				const std::string file = path.substr(8);
				body = &files[file];
				length = body->size();
				sendLength = !noLength.count(file);
				if (claimLength.count(file)) {
					length = claimLength[file];
				}
				head = "HTTP/1.1 200 OK\r\nContent-Type: audio/wav\r\n" +
				       (sendLength ? "Content-Length: " + std::to_string(length) + "\r\n"
						   : std::string()) +
				       "Connection: close\r\n\r\n";
			} else {
				head = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
			}
		}
		sendAll(c, head.data(), head.size());
		if (body) {
			sendAll(c, (const char *)body->data(),
				std::min(body->size(), sendLength ? length : body->size()));
		}
		shutdown(c, SD_SEND);
		while (recv(c, buf, sizeof(buf), 0) > 0) {
		}
		closesocket(c);
	}

	SOCKET listener_ = INVALID_SOCKET;
	std::thread thread_;
	std::vector<std::thread> workers_;
	std::atomic<bool> stop_{false};
	std::mutex m_;
	std::string session_ = "none";
	int auths_ = 0;
	int evictions_ = 0;
};

// ── a fake Windows output ──
struct Fake {
	std::mutex m;
	std::vector<std::string> opened;
	std::set<std::string> gone;      // endpoints that fail to open as unplugged
	std::multiset<std::string> live; // endpoints with a stream open now
	// One-shot faults, per endpoint (tests wait until no stream is open before setting one, so exactly the stream they
	// start next is hit):
	std::map<std::string, int> failOn; // the Nth write from now on a stream on it fails with DEVICE_INVALIDATED
	std::set<std::string> throwOn;     // the next writable() of a stream on it throws
	double energy = 0;                 // sum of |sample| ever written
	std::vector<std::string> endpointIds = {"{dev-A}", "{dev-B}"};
};
Fake g_fake;

class FakeOut : public cf::OutputStream {
public:
	FakeOut() { event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr); }
	~FakeOut() override
	{
		close();
		CloseHandle(event_);
	}
	HRESULT open(const std::string &id) override
	{
		std::lock_guard<std::mutex> l(g_fake.m);
		if (g_fake.gone.count(id)) {
			return AUDCLNT_E_DEVICE_INVALIDATED;
		}
		g_fake.opened.push_back(id);
		g_fake.live.insert(id);
		endpoint_ = id;
		return S_OK;
	}
	void close() override
	{
		std::lock_guard<std::mutex> l(g_fake.m);
		if (!endpoint_.empty()) {
			g_fake.live.erase(g_fake.live.find(endpoint_));
			endpoint_.clear();
		}
	}
	HANDLE event() const override { return event_; }
	HRESULT writable(UINT32 &frames) override
	{
		{
			std::lock_guard<std::mutex> l(g_fake.m);
			if (g_fake.throwOn.erase(endpoint_)) {
				throw std::runtime_error("fake mixer failure");
			}
		}
		frames = 4800; // 100 ms per wake, about real time
		return S_OK;
	}
	HRESULT write(const float *s, UINT32 frames) override
	{
		std::lock_guard<std::mutex> l(g_fake.m);
		const auto fail = g_fake.failOn.find(endpoint_);
		if (fail != g_fake.failOn.end() && --fail->second <= 0) {
			g_fake.failOn.erase(fail);
			return AUDCLNT_E_DEVICE_INVALIDATED;
		}
		for (UINT32 i = 0; i < frames * 2; ++i) {
			g_fake.energy += std::fabs(s[i]);
		}
		return S_OK;
	}

private:
	HANDLE event_;
	std::string endpoint_; // "" while closed
};

cf::SoundPlayer::Platform fakePlatform()
{
	cf::SoundPlayer::Platform p;
	p.endpoints = [] {
		std::lock_guard<std::mutex> l(g_fake.m);
		std::vector<cf::Endpoint> list;
		for (const auto &id : g_fake.endpointIds) {
			if (!g_fake.gone.count(id)) {
				list.push_back({id, id == "{dev-A}" ? "Speakers (A)" : "Desk (B)"});
			}
		}
		return list;
	};
	p.defaultEndpoint = [](bool) {
		return std::string("{dev-A}");
	};
	p.makeOutput = []() -> std::unique_ptr<cf::OutputStream> {
		return std::make_unique<FakeOut>();
	};
	p.deviceGone = cf::deviceGone;
	return p;
}

double energy()
{
	std::lock_guard<std::mutex> l(g_fake.m);
	return g_fake.energy;
}

std::vector<std::string> opened()
{
	std::lock_guard<std::mutex> l(g_fake.m);
	return g_fake.opened;
}

void failOn(const std::string &endpoint, int nthWrite)
{
	std::lock_guard<std::mutex> l(g_fake.m);
	g_fake.failOn[endpoint] = nthWrite;
}

bool waitFor(const std::function<bool()> &f, int ms);

// Every stream closed (an idle one closes after 1 s): the next sound opens a fresh one.
bool noStreams()
{
	return waitFor(
		[] {
			std::lock_guard<std::mutex> l(g_fake.m);
			return g_fake.live.empty();
		},
		5000);
}

// True when the output's energy grows by more than `by` within `ms` (the sound is heard).
bool rises(double by, int ms)
{
	const double e = energy();
	return waitFor([&] { return energy() > e + by; }, ms);
}

// True when nothing more is written for `ms` (silence).
bool staysSilent(int ms)
{
	std::this_thread::sleep_for(300ms); // the mixer's next pass drops what was stopped
	const double e = energy();
	std::this_thread::sleep_for(std::chrono::milliseconds(ms));
	return energy() == e;
}

// ── events ──
struct Ev {
	std::string event, id, reason;
};
std::mutex g_m;
std::vector<Ev> g_events;
std::vector<std::string> g_log;

std::vector<std::string> eventsOf(const std::string &id)
{
	std::lock_guard<std::mutex> l(g_m);
	std::vector<std::string> out;
	for (const auto &e : g_events) {
		if (e.id == id) {
			out.push_back(e.event.substr(6) + (e.reason.empty() ? "" : ":" + e.reason));
		}
	}
	return out;
}
std::string show(const std::vector<std::string> &v)
{
	std::string s;
	for (const auto &x : v) {
		s += x + " ";
	}
	return s;
}
bool waitFor(const std::function<bool()> &f, int ms)
{
	const auto end = Clock::now() + std::chrono::milliseconds(ms);
	while (Clock::now() < end) {
		if (f()) {
			return true;
		}
		std::this_thread::sleep_for(20ms);
	}
	return f();
}
// Waits for the sound's end (anything but started).
std::vector<std::string> waitEnd(const std::string &id, int ms)
{
	waitFor(
		[&] {
			for (const auto &e : eventsOf(id)) {
				if (e != "started") {
					return true;
				}
			}
			return false;
		},
		ms);
	return eventsOf(id);
}
bool is(const std::vector<std::string> &got, const std::vector<std::string> &want, const char *what)
{
	const bool ok = got == want;
	std::printf("%s %s: %s\n", ok ? "ok  " : "FAIL", what, show(got).c_str());
	return ok;
}

cf::SoundPlayer::Callbacks callbacks(std::function<void(const char *)> checkpoint = nullptr)
{
	cf::SoundPlayer::Callbacks cb;
	cb.event = [](const std::string &event, const json &d) {
		std::lock_guard<std::mutex> l(g_m);
		g_events.push_back({event, d.value("id", ""), d.value("reason", "")});
	};
	cb.log = [](const std::string &line) {
		std::lock_guard<std::mutex> l(g_m);
		g_log.push_back(line);
	};
	cb.checkpoint = std::move(checkpoint);
	return cb;
}

cf::SoundPlay sound(const std::string &id, const std::string &src, const std::string &sinkId = "default",
		    float volume = 1.0f)
{
	cf::SoundPlay p;
	p.id = id;
	p.src = src;
	p.volume = volume;
	p.sinkId = sinkId;
	return p;
}

// ── the decoder's bounds ──
void decoderBounds()
{
	std::string reason;
	{
		cf::SoundDecoder d(nullptr);
		CHECK(!d.openMemory(wav(1, 1, 16, 48000),
				    reason)); // 1 Hz: one input frame would be 48000 output frames
		CHECK(reason == cf::kSoundMissing);
	}
	{
		cf::SoundDecoder d(nullptr);
		CHECK(!d.openMemory(wav(48000, 64, 16, 4800), reason)); // 64 channels
		CHECK(reason == cf::kSoundMissing);
	}
	{
		// 8 kHz with 64 KiB packets: each packet is 65535 frames = 393210 output frames, over one step's cap.
		cf::SoundDecoder d(nullptr);
		const bool opened = d.openMemory(wav(8000, 1, 8, 65535 * 8, 65535), reason);
		std::vector<float> out;
		cf::SoundDecoder::Step step = cf::SoundDecoder::Step::Audio;
		if (opened) {
			while (step == cf::SoundDecoder::Step::Audio && out.size() < 10000000) {
				step = d.next(out, reason);
			}
		}
		std::printf("big packets: opened %d, step %d, reason '%s', %zu samples\n", (int)opened, (int)step,
			    reason.c_str(), out.size());
		CHECK(!opened || (step == cf::SoundDecoder::Step::Failed && reason == cf::kSoundDecode));
		CHECK(out.size() <= (std::size_t)cf::kMaxDecodeStepFrames * 2);
	}
	{
		// A normal 8 kHz file: decoded in steps no bigger than the cap, the right length (6x), mono on both sides.
		cf::SoundDecoder d(nullptr);
		CHECK(d.openMemory(wav(8000, 1, 16, 8000 * 4), reason));
		std::vector<float> out;
		std::size_t biggest = 0;
		cf::SoundDecoder::Step step = cf::SoundDecoder::Step::Audio;
		while (step == cf::SoundDecoder::Step::Audio) {
			const std::size_t before = out.size();
			step = d.next(out, reason);
			biggest = std::max(biggest, out.size() - before);
		}
		const long long frames = (long long)out.size() / 2;
		std::printf("8 kHz 4 s: %lld output frames, biggest step %zu samples\n", frames, biggest);
		CHECK(step == cf::SoundDecoder::Step::End);
		CHECK(std::llabs(frames - 48000LL * 4) < 200);
		CHECK(biggest <= (std::size_t)cf::kMaxDecodeStepFrames * 2);
		CHECK(out.size() > 1000 && out[1000] == out[1001]);
	}
}

} // namespace

int main()
{
	decoderBounds();

	TestServer server;
	CHECK(server.start());
	const std::string base = "http://127.0.0.1:" + std::to_string(server.port) + "/sounds/";
	server.files["short.wav"] = wav(48000, 2, 16, 24000);    // 0.5 s
	server.files["long.wav"] = wav(48000, 2, 16, 48000 * 6); // 6 s
	server.files["hz1.wav"] = wav(1, 1, 16, 100);
	server.files["bigpackets.wav"] = wav(8000, 1, 8, 65535 * 2, 65535);

	// ── 1. plays; device lost mid-sound: carries on on the default device, then stop(null) silences it ──
	{
		cf::SoundPlayer player(callbacks(), fakePlatform());
		player.engineReady(server.port, kToken);

		player.play(sound("s1", base + "short.wav"));
		CHECK(is(waitEnd("s1", 5000), {"started", "ended"}, "a short sound"));
		CHECK(energy() > 0);

		// The 6th write of the next {dev-B} stream fails as unplugged (a fault on that stream only).
		CHECK(noStreams());
		std::size_t before = opened().size();
		failOn("{dev-B}", 6);
		player.play(sound("s2", base + "long.wav", "{dev-B}"));
		CHECK(is(waitEnd("s2", 5000), {"started", "error:playback_error"}, "device lost: playback_error once"));
		CHECK(waitFor([&] { return opened().size() >= before + 2; }, 2000));
		std::vector<std::string> o = opened();
		CHECK(o.size() >= before + 2 && o[before] == "{dev-B}" && o[before + 1] == "{dev-A}");
		CHECK(rises(1000, 1000)); // it carries on, heard on the default device

		// Minor 5: the stream now plays on {dev-A}; a sound for {dev-B} (back again) opens a stream of its own.
		player.play(sound("s3", base + "short.wav", "{dev-B}", 0.0f));
		CHECK(is(waitEnd("s3", 5000), {"started", "ended"}, "the returning device gets its own stream"));
		o = opened();
		CHECK(o.size() >= before + 3 && o[before + 2] == "{dev-B}");

		player.stop(std::nullopt);
		CHECK(staysSilent(500)); // silenced
		CHECK(is(eventsOf("s2"), {"started", "error:playback_error"}, "nothing more for it"));
		CHECK(waitFor([&] { return player.budgetUsed() == 0; }, 3000));

		// engineGone also reaches a sound that carries on after a device loss: the loss moved it to a fresh {dev-A}
		// stream and it was heard there before engineGone.
		CHECK(noStreams());
		before = opened().size();
		failOn("{dev-B}", 6);
		player.play(sound("s4", base + "long.wav", "{dev-B}"));
		CHECK(is(waitEnd("s4", 5000), {"started", "error:playback_error"}, "a loss on a new stream"));
		CHECK(waitFor([&] { return opened().size() >= before + 2; }, 2000));
		o = opened();
		CHECK(o.size() >= before + 2 && o[before] == "{dev-B}" && o[before + 1] == "{dev-A}");
		CHECK(rises(1000, 1000));
		player.engineGone();
		CHECK(staysSilent(500));
		CHECK(is(eventsOf("s4"), {"started", "error:playback_error"}, "nothing more for it"));
		CHECK(waitFor([&] { return player.budgetUsed() == 0; }, 3000));
	}

	// ── 1b. a second loss on a stream that already fell back once: it moves to the default device again ──
	{
		cf::SoundPlayer player(callbacks(), fakePlatform());
		player.engineReady(server.port, kToken);
		CHECK(noStreams());
		const std::size_t before = opened().size();
		failOn("{dev-B}", 6);
		player.play(sound("l1", base + "long.wav", "{dev-B}"));
		CHECK(is(waitEnd("l1", 5000), {"started", "error:playback_error"}, "first loss"));
		CHECK(waitFor([&] { return opened().size() >= before + 2; }, 2000));
		// A sound that joins the fallen-back stream (the default device, {dev-A})...
		player.play(sound("l2", base + "long.wav"));
		CHECK(waitFor([&] { return eventsOf("l2").size() == 1; }, 5000));
		CHECK(opened().size() == before + 2); // it joined that stream, no new one
		// ...then the default device is lost too (its only stream is that one): it moves to the default device again
		// and both carry on.
		failOn("{dev-A}", 3);
		CHECK(is(waitEnd("l2", 5000), {"started", "error:playback_error"}, "second loss: playback_error once"));
		CHECK(waitFor([&] { return opened().size() >= before + 3; }, 2000));
		CHECK(opened().size() >= before + 3 && opened()[before + 2] == "{dev-A}");
		CHECK(rises(1000, 1000)); // still heard: not ended by the second loss
		CHECK(is(eventsOf("l1"), {"started", "error:playback_error"}, "the first sound says nothing more"));
		player.stop(std::nullopt);
		CHECK(staysSilent(500));
		CHECK(waitFor([&] { return player.budgetUsed() == 0; }, 3000));
	}

	// ── 1c. a mixer that throws: its sounds end with playback_error, the budget comes back, the next sound plays ──
	{
		cf::SoundPlayer player(callbacks(), fakePlatform());
		player.engineReady(server.port, kToken);
		CHECK(noStreams());
		player.play(sound("t1", base + "long.wav", "{dev-B}"));
		CHECK(waitFor([&] { return eventsOf("t1").size() == 1; }, 5000));
		CHECK(player.budgetUsed() > 0);
		{
			std::lock_guard<std::mutex> l(g_fake.m);
			g_fake.throwOn.insert("{dev-B}");
		}
		CHECK(is(waitEnd("t1", 5000), {"started", "error:playback_error"}, "the mixer threw"));
		CHECK(staysSilent(300));
		CHECK(waitFor([&] { return player.budgetUsed() == 0; }, 3000));
		CHECK(noStreams());
		const std::size_t before = opened().size();
		player.play(sound("t2", base + "short.wav", "{dev-B}"));
		CHECK(is(waitEnd("t2", 5000), {"started", "ended"}, "the next sound plays on a fresh stream"));
		CHECK(opened().size() == before + 1 && opened()[before] == "{dev-B}");
		CHECK(waitFor([&] { return player.budgetUsed() == 0; }, 3000));
		{
			std::lock_guard<std::mutex> l(g_m);
			CHECK(std::count(g_log.begin(), g_log.end(), std::string("a sound device's mixer failed")) ==
			      1);
		}
	}

	// ── 2. the decoder's bounds through the player ──
	{
		cf::SoundPlayer player(callbacks(), fakePlatform());
		player.engineReady(server.port, kToken);
		player.play(sound("b1", base + "hz1.wav"));
		CHECK(is(waitEnd("b1", 5000), {"error:unsupported_or_missing_file"}, "a 1 Hz WAV"));
		player.play(sound("b2", base + "bigpackets.wav"));
		CHECK(is(waitEnd("b2", 5000), {"error:decode_error"}, "64 KiB packets at 8 kHz"));
		CHECK(waitFor([&] { return player.budgetUsed() == 0; }, 3000));
	}

	// ── 3. a sound thread that throws still ends its sound ──
	{
		cf::SoundPlayer player(callbacks([](const char *stage) {
					       if (std::string(stage) == "opened") {
						       throw std::runtime_error("boom");
					       }
				       }),
				       fakePlatform());
		player.engineReady(server.port, kToken);
		player.play(sound("x1", base + "short.wav"));
		CHECK(is(waitEnd("x1", 5000), {"error:decode_error"}, "a throw before it played"));
		CHECK(waitFor([&] { return player.budgetUsed() == 0; }, 3000));
	}
	{
		cf::SoundPlayer player(callbacks([](const char *stage) {
					       if (std::string(stage) == "playing") {
						       throw std::bad_alloc();
					       }
				       }),
				       fakePlatform());
		player.engineReady(server.port, kToken);
		player.play(sound("x2", base + "long.wav"));
		CHECK(is(waitEnd("x2", 5000), {"started", "error:playback_error"}, "a throw while it played"));
		std::this_thread::sleep_for(300ms);
		const double e = energy();
		std::this_thread::sleep_for(400ms);
		CHECK(energy() == e); // it stopped
		CHECK(is(eventsOf("x2"), {"started", "error:playback_error"}, "one end only"));
		CHECK(waitFor([&] { return player.budgetUsed() == 0; }, 3000));
	}

	// ── 4. memory: per-file cap (by Content-Length, and while reading), and the shared budget ──
	{
		// The per-sound allowance for decoded audio: (2 s ahead + 100 ms + one 5 s step) at 48 kHz stereo float.
		const std::size_t pcm = (96000 + 4800 + (std::size_t)cf::kMaxDecodeStepFrames) * 8;
		cf::SoundPlayer::Platform p = fakePlatform();
		p.maxFileBytes = 1024 * 1024;
		p.budgetBytes = 2 * pcm + 1024 * 1024;                // room for one playing file + its audio, not two
		server.files["over.wav"] = wav(48000, 2, 16, 300000); // 1.2 MB > 1 MiB
		server.files["over-nolen.wav"] = server.files["over.wav"];
		server.noLength.insert("over-nolen.wav");
		server.files["liar.wav"] = wav(48000, 2, 16, 1000); // says 50 MiB
		server.claimLength["liar.wav"] = 50u * 1024 * 1024;
		server.files["fits.wav"] = wav(48000, 2, 16, 48000 * 4); // 768 KB, 4 s
		server.files["fits-nolen.wav"] = wav(48000, 2, 16, 24000);
		server.noLength.insert("fits-nolen.wav");

		cf::SoundPlayer player(callbacks(), p);
		player.engineReady(server.port, kToken);
		auto t0 = Clock::now();
		player.play(sound("m1", base + "liar.wav"));
		CHECK(is(waitEnd("m1", 5000), {"error:unsupported_or_missing_file"}, "Content-Length over the cap"));
		std::printf(
			"  refused in %lld ms\n",
			(long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count());
		player.play(sound("m2", base + "over.wav"));
		CHECK(is(waitEnd("m2", 5000), {"error:unsupported_or_missing_file"}, "a 1.2 MB file over a 1 MiB cap"));
		player.play(sound("m3", base + "over-nolen.wav"));
		CHECK(is(waitEnd("m3", 5000), {"error:unsupported_or_missing_file"},
			 "the same without Content-Length"));
		player.play(sound("m4", base + "fits-nolen.wav"));
		CHECK(is(waitEnd("m4", 5000), {"started", "ended"}, "a small one without Content-Length plays"));

		player.play(sound("m5", base + "fits.wav"));
		CHECK(waitFor([&] { return eventsOf("m5").size() == 1; }, 5000));
		std::printf("  budget in use while m5 plays: %zu of %zu\n", player.budgetUsed(), p.budgetBytes);
		CHECK(player.budgetUsed() > pcm && player.budgetUsed() <= p.budgetBytes);
		player.play(sound("m6", base + "fits.wav"));
		CHECK(is(waitEnd("m6", 5000), {"error:unsupported_or_missing_file"}, "a second one over the budget"));
		player.stop(std::string("m5"));
		CHECK(is(waitEnd("m5", 2000), {"started", "ended"}, "stopped"));
		CHECK(waitFor([&] { return player.budgetUsed() == 0; }, 3000));
		player.play(sound("m7", base + "fits.wav"));
		CHECK(waitFor([&] { return eventsOf("m7").size() == 1; }, 5000));
		CHECK(is(eventsOf("m7"), {"started"}, "room again once it was given back"));
		player.stop(std::nullopt);
		{
			std::lock_guard<std::mutex> l(g_m);
			int budgetLines = 0;
			for (const auto &line : g_log) {
				budgetLines += line.find("memory budget") != std::string::npos;
			}
			CHECK(budgetLines == 1); // logged once
		}
	}

	// ── 5. no event and no log line after shutdown ──
	{
		cf::SoundPlayer player(callbacks(), fakePlatform());
		player.engineReady(server.port, kToken);
		player.play(sound("z1", base + "long.wav"));
		CHECK(waitFor([&] { return eventsOf("z1").size() == 1; }, 5000));
		std::size_t logs, events;
		{
			std::lock_guard<std::mutex> l(g_m);
			logs = g_log.size();
			events = g_events.size();
		}
		player.shutdown();
		failOn("{dev-A}", 1); // would log "went away" if anything still ran
		player.play(sound("z2", base + "nope.wav"));
		player.tone(cf::ToneKind::Done, "default", "");
		std::this_thread::sleep_for(500ms);
		std::lock_guard<std::mutex> l(g_m);
		CHECK(g_log.size() == logs);
		CHECK(g_events.size() == events);
	}

	// ── 6. a session the engine forgot: one new /auth, then it plays ──
	{
		{
			std::lock_guard<std::mutex> l(g_fake.m);
			g_fake.failOn.clear();
		}
		cf::SoundPlayer player(callbacks(), fakePlatform());
		player.engineReady(server.port, kToken);
		player.play(sound("a1", base + "short.wav", "default", 0.0f));
		CHECK(is(waitEnd("a1", 5000), {"started", "ended"}, "first"));
		const int before = server.auths();
		server.evict();
		player.play(sound("a2", base + "short.wav", "default", 0.0f));
		CHECK(is(waitEnd("a2", 5000), {"started", "ended"}, "after the eviction"));
		CHECK(server.auths() == before + 1);
		player.play(sound("a3", base + "short.wav", "default", 0.0f));
		CHECK(is(waitEnd("a3", 5000), {"started", "ended"}, "the new session is kept"));
		CHECK(server.auths() == before + 1);
	}

	server.stop();
	return CHECK_RESULT();
}
