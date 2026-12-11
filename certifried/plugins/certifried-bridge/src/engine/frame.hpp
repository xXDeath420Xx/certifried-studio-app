#pragma once

// The framed stdio protocol between the bridge and studio-engine (Task 2.2, desktop/studio/src/engine/host-link.js):
//
//   u32 little-endian N (counts the type byte), 1 type byte, then N-1 payload bytes.
//     type 0x01  UTF-8 JSON
//     type 0x02  a mic PCM frame (bridge to engine only): float32 LE level, then 512 Int16 LE samples (N = 1 + 1028)
//   N is at most kMaxFrame (1 MiB). N = 0 or N > 1 MiB is a protocol error: the stream cannot be trusted again.
//
// No libobs, no Windows: unit tested in tests/frame-test.cpp.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cf {

struct Frame {
	static constexpr std::uint8_t kTypeJson = 0x01;
	static constexpr std::uint8_t kTypePcm = 0x02;
	static constexpr std::uint32_t kMaxFrame = 1024 * 1024; // the largest N
	static constexpr std::size_t kPcmSamples = 512;
	static constexpr std::size_t kPcmBytes = 4 + kPcmSamples * 2; // 1028

	std::uint8_t type = 0;
	std::string payload;

	// One whole frame. The caller keeps payload.size() + 1 <= kMaxFrame (fitsPayload).
	static std::string encode(std::uint8_t type, std::string_view payload);
	static bool fitsPayload(std::size_t payloadBytes) { return payloadBytes + 1 <= kMaxFrame; }

	// A type-0x02 frame: level, then exactly kPcmSamples samples.
	static std::string encodePcm(float level, const std::int16_t *samples);
	// Reads a PCM payload; false unless it is exactly kPcmBytes long. samples gets kPcmSamples values.
	static bool decodePcm(std::string_view payload, float &level, std::vector<std::int16_t> &samples);
};

// Splits a byte stream into frames. After a protocol error it ignores everything (as the engine's decoder does).
class FrameDecoder {
public:
	explicit FrameDecoder(std::uint32_t maxFrame = Frame::kMaxFrame) : maxFrame_(maxFrame) {}

	// Appends bytes and moves every complete frame to `out`. Returns false on a protocol error (N = 0 or N > max);
	// `error()` then says which, and every later push returns false.
	bool push(const char *data, std::size_t size, std::vector<Frame> &out);
	bool push(std::string_view bytes, std::vector<Frame> &out) { return push(bytes.data(), bytes.size(), out); }

	bool broken() const { return broken_; }
	const std::string &error() const { return error_; }
	std::size_t buffered() const { return buf_.size() - pos_; }

private:
	std::uint32_t maxFrame_;
	std::string buf_;
	std::size_t pos_ = 0;
	bool broken_ = false;
	std::string error_;
};

} // namespace cf
