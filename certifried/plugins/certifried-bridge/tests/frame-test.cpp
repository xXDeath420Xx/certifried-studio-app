#include "check.hpp"
#include "engine/frame.hpp"

#include <cstdint>
#include <string>
#include <vector>

using cf::Frame;
using cf::FrameDecoder;

static std::string fromHex(const std::string &hex)
{
	std::string out;
	for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
		out.push_back(static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16)));
	}
	return out;
}

static std::string le32(std::uint32_t n)
{
	std::string s(4, '\0');
	for (int i = 0; i < 4; ++i) {
		s[i] = static_cast<char>((n >> (8 * i)) & 0xff);
	}
	return s;
}

int main()
{
	// Byte for byte against the engine's encoder (desktop/studio/src/engine/host-link.js, Node 22):
	//   encodeJson({event:'host.quit', data:null}).toString('hex')
	const std::string quitJson = R"({"event":"host.quit","data":null})";
	CHECK(Frame::encode(Frame::kTypeJson, quitJson) ==
	      fromHex("22000000017b226576656e74223a22686f73742e71756974222c2264617461223a6e756c6c7d"));

	//   encodePcm(0.25, Int16Array s with s[i] = (i*97 - 20000) | 0): 1033 bytes; head and tail below.
	std::vector<std::int16_t> samples(Frame::kPcmSamples);
	for (std::size_t i = 0; i < samples.size(); ++i) {
		samples[i] = static_cast<std::int16_t>(static_cast<int>(i) * 97 - 20000);
	}
	const std::string pcm = Frame::encodePcm(0.25f, samples.data());
	CHECK(pcm.size() == 1033);
	CHECK(pcm.substr(0, 16) == fromHex("05040000020000803ee0b141b2a2b203"));
	CHECK(pcm.substr(pcm.size() - 8) == fromHex("5c72bd721e737f73"));
	// Every sample, little-endian, after the 4-byte length, the type and the float level.
	bool allSamples = true;
	for (std::size_t i = 0; i < samples.size(); ++i) {
		const auto v = static_cast<std::uint16_t>(samples[i]);
		allSamples = allSamples && static_cast<unsigned char>(pcm[9 + 2 * i]) == (v & 0xff) &&
			     static_cast<unsigned char>(pcm[10 + 2 * i]) == (v >> 8);
	}
	CHECK(allSamples);

	// Round trip: JSON and PCM through the decoder.
	{
		FrameDecoder d;
		std::vector<Frame> got;
		const std::string json = R"({"id":7,"result":{"ok":true}})";
		CHECK(d.push(Frame::encode(Frame::kTypeJson, json) + pcm, got));
		CHECK(got.size() == 2);
		CHECK(got[0].type == Frame::kTypeJson && got[0].payload == json);
		CHECK(got[1].type == Frame::kTypePcm && got[1].payload.size() == Frame::kPcmBytes);
		float level = 0;
		std::vector<std::int16_t> back;
		CHECK(Frame::decodePcm(got[1].payload, level, back));
		CHECK(level == 0.25f);
		CHECK(back == samples);
		CHECK(d.buffered() == 0);
	}

	// PCM payloads must be exactly 1028 bytes (the engine refuses anything else).
	{
		float level = 0;
		std::vector<std::int16_t> back;
		CHECK(!Frame::decodePcm(std::string(1027, '\0'), level, back));
		CHECK(!Frame::decodePcm(std::string(1029, '\0'), level, back));
		CHECK(!Frame::decodePcm(std::string(), level, back));
	}

	// Partial frames: one byte at a time, then split across the header and the payload.
	{
		const std::string a =
			Frame::encode(Frame::kTypeJson, R"({"event":"engine.ready","data":{"httpPort":51234}})");
		const std::string b = Frame::encode(Frame::kTypeJson, "{}");
		const std::string stream = a + b;

		FrameDecoder d;
		std::vector<Frame> got;
		for (char c : stream) {
			CHECK(d.push(&c, 1, got));
		}
		CHECK(got.size() == 2);
		CHECK(got[0].payload == R"({"event":"engine.ready","data":{"httpPort":51234}})");
		CHECK(got[1].payload == "{}");

		for (std::size_t cut = 1; cut < stream.size(); ++cut) {
			FrameDecoder d2;
			std::vector<Frame> got2;
			CHECK(d2.push(stream.data(), cut, got2));
			CHECK(d2.push(stream.data() + cut, stream.size() - cut, got2));
			CHECK(got2.size() == 2);
		}

		// Nothing is delivered until the whole frame is there.
		FrameDecoder d3;
		std::vector<Frame> got3;
		CHECK(d3.push(a.data(), a.size() - 1, got3));
		CHECK(got3.empty());
		CHECK(d3.push(a.data() + a.size() - 1, 1, got3));
		CHECK(got3.size() == 1);
	}

	// A frame of exactly 1 MiB (N counts the type byte) is accepted.
	{
		const std::string payload(Frame::kMaxFrame - 1, 'x');
		CHECK(Frame::fitsPayload(payload.size()));
		CHECK(!Frame::fitsPayload(payload.size() + 1));
		FrameDecoder d;
		std::vector<Frame> got;
		CHECK(d.push(Frame::encode(Frame::kTypeJson, payload), got));
		CHECK(got.size() == 1 && got[0].payload.size() == Frame::kMaxFrame - 1);
	}

	// The oversize frame is rejected as soon as its length is read, and the decoder stays broken.
	{
		FrameDecoder d;
		std::vector<Frame> got;
		CHECK(!d.push(le32(Frame::kMaxFrame + 1), got));
		CHECK(d.broken());
		CHECK(d.error() == "bad_frame_length");
		CHECK(got.empty());
		CHECK(!d.push(Frame::encode(Frame::kTypeJson, "{}"), got));
		CHECK(got.empty());
	}
	{
		FrameDecoder d;
		std::vector<Frame> got;
		CHECK(!d.push(le32(0xffffffffu) + "\x01", got));
		CHECK(d.broken());
	}

	// N = 0 is rejected too; frames before the bad one are still delivered.
	{
		FrameDecoder d;
		std::vector<Frame> got;
		CHECK(!d.push(Frame::encode(Frame::kTypeJson, "{}") + le32(0), got));
		CHECK(got.size() == 1);
		CHECK(d.error() == "bad_frame_length");
	}

	// A smaller limit is honoured (the engine's maxFrame option).
	{
		FrameDecoder d(16);
		std::vector<Frame> got;
		CHECK(d.push(Frame::encode(Frame::kTypeJson, std::string(15, 'a')), got));
		CHECK(!d.push(Frame::encode(Frame::kTypeJson, std::string(16, 'a')), got));
		CHECK(got.size() == 1);
	}

	return CHECK_RESULT();
}
