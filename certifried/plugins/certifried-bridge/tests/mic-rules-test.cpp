#include "check.hpp"
#include "audio/mic-rules.hpp"

#include <chrono>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono;
using cf::MicCandidate;
using cf::MicWatch;
using cf::SampleRing;
using nlohmann::json;

int main()
{
	// mic.start's params.
	{
		std::string id = "x";
		CHECK(cf::parseMicStart(json{{"deviceId", "Mic/Aux"}}, id).empty());
		CHECK(id == "Mic/Aux");
		CHECK(cf::parseMicStart(json::object(), id).empty());
		CHECK(id.empty());
		id = "x";
		CHECK(cf::parseMicStart(json{{"deviceId", nullptr}}, id).empty());
		CHECK(id.empty());
		CHECK(cf::parseMicStart(nullptr, id).empty()); // the shim may send no params at all
		CHECK(id.empty());
		CHECK(cf::parseMicStart(json{{"deviceId", std::string(200, 'a')}}, id).empty());
		CHECK(!cf::parseMicStart(json{{"deviceId", std::string(201, 'a')}}, id).empty());
		CHECK(!cf::parseMicStart(json{{"deviceId", 5}}, id).empty());
		CHECK(!cf::parseMicStart(json{{"deviceId", json::array()}}, id).empty());
		CHECK(!cf::parseMicStart(json::array(), id).empty());
		CHECK(!cf::parseMicStart(json("Mic/Aux"), id).empty());
	}

	// The names that mean OBS's default mic.
	{
		CHECK(cf::isDefaultMicName(""));
		CHECK(cf::isDefaultMicName("default"));
		CHECK(cf::isDefaultMicName("communications"));
		CHECK(!cf::isDefaultMicName("Mic/Aux"));
		CHECK(!cf::isDefaultMicName("Default"));
		CHECK(!cf::isDefaultMicName(" "));
	}

	// mic.sources: tappable sources only, each name once; microphones first (Mic/Aux, then other input captures),
	// desktop audio last, so Studio's own fallback (the first entry that is not a mixer bus) is never desktop audio.
	{
		const std::vector<MicCandidate> c = {
			{"Desktop Audio", "wasapi_output_capture", true, false, 1},
			{"Mic/Aux", "wasapi_input_capture", true, false, 3},
			{"Scene", "scene", true, true, 0}, // composite: no audio callback
			{"Webcam", "dshow_input", true, false, 0},
			{"Image", "image_source", false, false, 0},          // no audio
			{"Mic/Aux", "wasapi_input_capture", true, false, 0}, // also in a scene: listed once
			{"", "ffmpeg_source", true, false, 0},               // no name
			{"Group", "group", true, true, 0},
		};
		CHECK(cf::tappable(c[1]));
		CHECK(!cf::tappable(c[2]));
		CHECK(!cf::tappable(c[4]));
		CHECK(!cf::tappable(c[6]));
		const json list = cf::micSourceList(c);
		CHECK(list == json::parse(R"([{"id":"Mic/Aux","label":"Mic/Aux","group":"mic"},)"
					  R"({"id":"Webcam","label":"Webcam","group":"other"},)"
					  R"({"id":"Desktop Audio","label":"Desktop Audio","group":"desktop"}])"));
		const json ordered = cf::micSourceList({
			{"Desktop Audio", "wasapi_output_capture", true, false, 1},
			{"Desktop Audio 2", "wasapi_output_capture", true, false, 2},
			{"Mic/Aux 2", "wasapi_input_capture", true, false, 4},
			{"Mic/Aux", "wasapi_input_capture", true, false, 3},
			{"Game", "wasapi_process_output_capture", true, false, 0},
			{"Music", "ffmpeg_source", true, false, 0},
			{"Headset", "wasapi_input_capture", true, false, 0},
		});
		std::vector<std::string> ids;
		for (const json &e : ordered) {
			ids.push_back(e["id"].get<std::string>());
		}
		CHECK((ids == std::vector<std::string>{"Mic/Aux", "Mic/Aux 2", "Headset", "Music", "Desktop Audio",
						       "Desktop Audio 2", "Game"}));
		// Task 2.10b fix round 1: each entry says its group (the same classification as the order), so Studio can
		// pick only a microphone: mic (Mic/Aux channel, wasapi_input_capture), other, desktop (channels 1-2,
		// desktop and application audio).
		std::vector<std::string> groups;
		for (const json &e : ordered) {
			groups.push_back(e["group"].get<std::string>());
		}
		CHECK((groups ==
		       std::vector<std::string>{"mic", "mic", "mic", "other", "desktop", "desktop", "desktop"}));
		CHECK(cf::micSourceList({}) == json::array());
	}

	// An empty name: Mic/Aux (channel 3) if present, else the first wasapi_input_capture, else nothing.
	{
		CHECK(cf::pickDefaultMic({{"Desktop Audio", "wasapi_output_capture", true, false, 1},
					  {"Headset", "wasapi_input_capture", true, false, 0},
					  {"Mikrofon/AUX", "wasapi_input_capture", true, false, 3}}) == "Mikrofon/AUX");
		CHECK(cf::pickDefaultMic({{"Desktop Audio", "wasapi_output_capture", true, false, 1},
					  {"Music", "ffmpeg_source", true, false, 0},
					  {"Headset", "wasapi_input_capture", true, false, 0},
					  {"Second", "wasapi_input_capture", true, false, 0}}) == "Headset");
		// A Mic/Aux channel holding something without audio does not count.
		CHECK(cf::pickDefaultMic({{"Odd", "image_source", false, false, 3},
					  {"Headset", "wasapi_input_capture", true, false, 4}}) == "Headset");
		CHECK(cf::pickDefaultMic({{"Desktop Audio", "wasapi_output_capture", true, false, 1}}).empty());
		CHECK(cf::pickDefaultMic({}).empty());
	}

	// The watchdog: armed by the first frame; Lost once after more than 3 s without audio; Back when audio returns.
	{
		const MicWatch::Clock::time_point t0{};
		MicWatch w;
		CHECK(w.tick(t0 + seconds(60)) ==
		      MicWatch::Event::None); // never armed: a slow start is not a lost device
		CHECK(w.frames(t0) == MicWatch::Event::None);
		CHECK(w.tick(t0 + milliseconds(3000)) == MicWatch::Event::None);
		CHECK(w.tick(t0 + milliseconds(3001)) == MicWatch::Event::Lost);
		CHECK(w.lost());
		CHECK(w.tick(t0 + seconds(10)) == MicWatch::Event::None); // said once
		CHECK(w.frames(t0 + seconds(11)) == MicWatch::Event::Back);
		CHECK(!w.lost());
		CHECK(w.frames(t0 + seconds(11) + milliseconds(32)) == MicWatch::Event::None);
		CHECK(w.tick(t0 + seconds(13)) == MicWatch::Event::None);
		CHECK(w.tick(t0 + seconds(15)) == MicWatch::Event::Lost); // lost again later: said again

		w.reset();
		CHECK(!w.lost());
		CHECK(w.tick(t0 + seconds(100)) == MicWatch::Event::None); // disarmed by reset
	}

	// The ring: interleaves planes, wraps, drops what does not fit (whole), and discard() forgets.
	{
		SampleRing ring(16);
		CHECK(ring.capacity() == 16);
		const float l[4] = {1, 2, 3, 4};
		const float r[4] = {-1, -2, -3, -4};
		const float *planes[2] = {l, r};
		CHECK(ring.write(planes, 2, 4)); // 8 samples
		CHECK(ring.available() == 8);
		float out[32] = {};
		CHECK(ring.read(out, 4) == 4);
		CHECK(out[0] == 1 && out[1] == -1 && out[2] == 2 && out[3] == -2);
		CHECK(ring.write(planes, 2, 4));  // 4 + 8 = 12, wraps past the end
		CHECK(!ring.write(planes, 2, 4)); // 12 + 8 > 16: dropped whole
		CHECK(ring.dropped() == 1);
		CHECK(ring.available() == 12);
		CHECK(ring.read(out, 32) == 12);
		const float want[12] = {3, -3, 4, -4, 1, -1, 2, -2, 3, -3, 4, -4};
		bool same = true;
		for (int i = 0; i < 12; ++i) {
			same = same && out[i] == want[i];
		}
		CHECK(same);
		CHECK(ring.available() == 0);
		CHECK(ring.read(out, 32) == 0);

		CHECK(ring.write(planes, 1, 3));
		ring.discard();
		CHECK(ring.available() == 0);
		CHECK(ring.write(planes, 2, 0)); // nothing to write is not a drop
		CHECK(!ring.write(nullptr, 2, 4));
		const float *nullPlane[2] = {l, nullptr};
		CHECK(!ring.write(nullPlane, 2, 4)); // a missing plane: dropped, never read
		CHECK(ring.available() == 0);

		SampleRing odd(10);
		CHECK(odd.capacity() == 16);
	}

	// The ring between two threads: everything written arrives in order, or is counted as dropped.
	{
		SampleRing ring(1 << 12);
		constexpr int kChunks = 20000;
		std::thread producer([&ring] {
			float buf[64];
			const float *planes[1] = {buf};
			float v = 0;
			for (int c = 0; c < kChunks; ++c) {
				for (float &s : buf) {
					s = v++;
				}
				if (!ring.write(planes, 1, 64)) {
					v -= 64; // dropped whole: write the same values again
					--c;
					std::this_thread::yield();
				}
			}
		});
		float next = 0;
		bool ordered = true;
		float out[256];
		while (next < (float)(kChunks * 64)) {
			const std::size_t n = ring.read(out, 256);
			for (std::size_t i = 0; i < n; ++i) {
				ordered = ordered && out[i] == next;
				next += 1;
			}
			if (!n) {
				std::this_thread::yield();
			}
		}
		producer.join();
		CHECK(ordered);
		CHECK(ring.available() == 0);
	}

	return CHECK_RESULT();
}
