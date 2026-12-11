#include "engine/frame.hpp"

#include <cstring>

namespace cf {

namespace {

void putLe32(std::string &out, std::uint32_t v)
{
	for (int i = 0; i < 4; ++i) {
		out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
	}
}

std::uint32_t getLe32(const char *p)
{
	std::uint32_t v = 0;
	for (int i = 0; i < 4; ++i) {
		v |= static_cast<std::uint32_t>(static_cast<unsigned char>(p[i])) << (8 * i);
	}
	return v;
}

} // namespace

std::string Frame::encode(std::uint8_t type, std::string_view payload)
{
	std::string out;
	out.reserve(5 + payload.size());
	putLe32(out, static_cast<std::uint32_t>(payload.size() + 1));
	out.push_back(static_cast<char>(type));
	out.append(payload.data(), payload.size());
	return out;
}

std::string Frame::encodePcm(float level, const std::int16_t *samples)
{
	std::string payload;
	payload.reserve(kPcmBytes);
	std::uint32_t bits = 0;
	static_assert(sizeof(bits) == sizeof(level), "float is 32-bit");
	std::memcpy(&bits, &level, sizeof(bits));
	putLe32(payload, bits);
	for (std::size_t i = 0; i < kPcmSamples; ++i) {
		const auto v = static_cast<std::uint16_t>(samples[i]);
		payload.push_back(static_cast<char>(v & 0xff));
		payload.push_back(static_cast<char>(v >> 8));
	}
	return encode(kTypePcm, payload);
}

bool Frame::decodePcm(std::string_view payload, float &level, std::vector<std::int16_t> &samples)
{
	if (payload.size() != kPcmBytes) {
		return false;
	}
	const std::uint32_t bits = getLe32(payload.data());
	std::memcpy(&level, &bits, sizeof(level));
	samples.resize(kPcmSamples);
	for (std::size_t i = 0; i < kPcmSamples; ++i) {
		const auto lo = static_cast<unsigned char>(payload[4 + 2 * i]);
		const auto hi = static_cast<unsigned char>(payload[5 + 2 * i]);
		samples[i] = static_cast<std::int16_t>(static_cast<std::uint16_t>(lo | (hi << 8)));
	}
	return true;
}

bool FrameDecoder::push(const char *data, std::size_t size, std::vector<Frame> &out)
{
	if (broken_) {
		return false;
	}
	if (size == 0) {
		return true;
	}
	// Drop what was already consumed before growing the buffer, so it never holds more than one partial frame.
	if (pos_ > 0) {
		buf_.erase(0, pos_);
		pos_ = 0;
	}
	buf_.append(data, size);

	while (buf_.size() - pos_ >= 4) {
		const std::uint32_t n = getLe32(buf_.data() + pos_);
		if (n == 0 || n > maxFrame_) {
			broken_ = true;
			error_ = "bad_frame_length";
			buf_.clear();
			pos_ = 0;
			return false;
		}
		if (buf_.size() - pos_ < 4 + static_cast<std::size_t>(n)) {
			break;
		}
		Frame f;
		f.type = static_cast<std::uint8_t>(buf_[pos_ + 4]);
		f.payload.assign(buf_.data() + pos_ + 5, n - 1);
		pos_ += 4 + static_cast<std::size_t>(n);
		out.push_back(std::move(f));
	}
	return true;
}

} // namespace cf
