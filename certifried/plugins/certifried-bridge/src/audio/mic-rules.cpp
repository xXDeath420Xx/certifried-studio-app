#include "audio/mic-rules.hpp"

#include <algorithm>
#include <set>

namespace cf {

using nlohmann::json;

std::string parseMicStart(const json &params, std::string &deviceId)
{
	deviceId.clear();
	if (params.is_null()) {
		return "";
	}
	if (!params.is_object()) {
		return "mic.start needs an object";
	}
	const auto it = params.find("deviceId");
	if (it == params.end() || it->is_null()) {
		return "";
	}
	if (!it->is_string()) {
		return "deviceId must be a string";
	}
	const std::string &id = it->get_ref<const std::string &>();
	if (id.size() > 200) {
		return "deviceId is too long";
	}
	deviceId = id;
	return "";
}

bool isDefaultMicName(const std::string &deviceId)
{
	return deviceId.empty() || deviceId == "default" || deviceId == "communications";
}

bool tappable(const MicCandidate &c)
{
	return c.audio && !c.composite && !c.name.empty();
}

namespace {

// Microphones first, desktop audio last (see micSourceList).
int micRank(const MicCandidate &c)
{
	if (c.channel == kMicAuxChannel) {
		return 0;
	}
	if (c.kind == "wasapi_input_capture") {
		return 1;
	}
	if (c.channel == 1 || c.channel == 2 || c.kind == "wasapi_output_capture" ||
	    c.kind == "wasapi_process_output_capture") {
		return 3;
	}
	return 2;
}

} // namespace

json micSourceList(const std::vector<MicCandidate> &candidates)
{
	std::vector<MicCandidate> sorted = candidates;
	std::stable_sort(sorted.begin(), sorted.end(),
			 [](const MicCandidate &a, const MicCandidate &b) { return micRank(a) < micRank(b); });
	json list = json::array();
	std::set<std::string> seen;
	for (const MicCandidate &c : sorted) {
		if (tappable(c) && seen.insert(c.name).second) {
			const int rank = micRank(c);
			list.push_back({{"id", c.name},
					{"label", c.name},
					{"group", rank <= 1   ? "mic"
						  : rank == 2 ? "other"
							      : "desktop"}});
		}
	}
	return list;
}

std::string pickDefaultMic(const std::vector<MicCandidate> &candidates)
{
	for (const MicCandidate &c : candidates) {
		if (c.channel == kMicAuxChannel && tappable(c)) {
			return c.name;
		}
	}
	for (const MicCandidate &c : candidates) {
		if (c.kind == "wasapi_input_capture" && tappable(c)) {
			return c.name;
		}
	}
	return "";
}

void MicWatch::reset()
{
	armed_ = false;
	lost_ = false;
	last_ = {};
}

MicWatch::Event MicWatch::frames(Clock::time_point now)
{
	armed_ = true;
	last_ = now;
	if (lost_) {
		lost_ = false;
		return Event::Back;
	}
	return Event::None;
}

MicWatch::Event MicWatch::tick(Clock::time_point now)
{
	if (!armed_ || lost_ || now - last_ <= kSilent) {
		return Event::None;
	}
	lost_ = true;
	return Event::Lost;
}

namespace {

std::size_t roundUpPow2(std::size_t n)
{
	std::size_t p = 1;
	while (p < n) {
		p <<= 1;
	}
	return p;
}

} // namespace

SampleRing::SampleRing(std::size_t capacityPow2)
	: buf_(new float[roundUpPow2(std::max<std::size_t>(capacityPow2, 2))]),
	  mask_(roundUpPow2(std::max<std::size_t>(capacityPow2, 2)) - 1)
{
}

bool SampleRing::write(const float *const *planes, std::size_t channels, std::size_t frames)
{
	if (!frames) {
		return true;
	}
	bool usable = planes && channels > 0;
	for (std::size_t c = 0; usable && c < channels; ++c) {
		usable = planes[c] != nullptr;
	}
	if (!usable) {
		dropped_.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
	// One writer at a time, without waiting: a second one drops its chunk.
	if (writing_.exchange(true, std::memory_order_acquire)) {
		dropped_.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
	const std::uint64_t head = head_.load(std::memory_order_relaxed);
	const std::uint64_t tail = tail_.load(std::memory_order_acquire);
	const std::size_t need = frames * channels;
	if (need > capacity() - (std::size_t)(head - tail)) {
		writing_.store(false, std::memory_order_release);
		dropped_.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
	std::uint64_t at = head;
	for (std::size_t i = 0; i < frames; ++i) {
		for (std::size_t c = 0; c < channels; ++c) {
			buf_[(std::size_t)(at++) & mask_] = planes[c][i];
		}
	}
	head_.store(at, std::memory_order_release);
	writing_.store(false, std::memory_order_release);
	return true;
}

std::size_t SampleRing::read(float *out, std::size_t maxSamples)
{
	const std::uint64_t tail = tail_.load(std::memory_order_relaxed);
	const std::uint64_t head = head_.load(std::memory_order_acquire);
	const std::size_t n = std::min<std::size_t>((std::size_t)(head - tail), maxSamples);
	for (std::size_t i = 0; i < n; ++i) {
		out[i] = buf_[(std::size_t)(tail + i) & mask_];
	}
	tail_.store(tail + n, std::memory_order_release);
	return n;
}

std::size_t SampleRing::available() const
{
	return (std::size_t)(head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_relaxed));
}

void SampleRing::discard()
{
	tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
}

} // namespace cf
