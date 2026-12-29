#include "header-check.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace cf::veyra {

namespace {

// Length of the UTF-8 sequence starting at s[i] (1..4), or 0 when it is not valid there.
std::size_t utf8Sequence(const unsigned char *s, std::size_t n, std::size_t i)
{
	const unsigned char c = s[i];
	std::size_t len = 0;
	unsigned min = 0;
	unsigned cp = 0;
	if (c < 0x80) {
		return 1;
	} else if ((c & 0xE0) == 0xC0) {
		len = 2;
		cp = c & 0x1F;
		min = 0x80;
	} else if ((c & 0xF0) == 0xE0) {
		len = 3;
		cp = c & 0x0F;
		min = 0x800;
	} else if ((c & 0xF8) == 0xF0) {
		len = 4;
		cp = c & 0x07;
		min = 0x10000;
	} else {
		return 0;
	}
	if (i + len > n) {
		return 0;
	}
	for (std::size_t k = 1; k < len; ++k) {
		if ((s[i + k] & 0xC0) != 0x80) {
			return 0;
		}
		cp = (cp << 6) | (s[i + k] & 0x3F);
	}
	if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
		return 0;
	}
	return len;
}

} // namespace

std::string safeText(const char *bytes, std::size_t size, std::size_t maxBytes)
{
	std::string out;
	if (!bytes || size == 0) {
		return out;
	}
	std::size_t n = 0;
	while (n < size && bytes[n] != '\0') {
		++n;
	}
	const auto *s = reinterpret_cast<const unsigned char *>(bytes);
	for (std::size_t i = 0; i < n;) {
		const std::size_t len = utf8Sequence(s, n, i);
		if (out.size() + std::max<std::size_t>(len, 1) > maxBytes) {
			break;
		}
		if (len == 0) {
			out += '?';
			++i;
		} else if (len == 1) {
			out += (s[i] < 0x20 || s[i] == 0x7F) ? '?' : static_cast<char>(s[i]);
			++i;
		} else {
			out.append(bytes + i, len);
			i += len;
		}
	}
	return out;
}

std::string safeStatusText(const char *bytes, std::size_t size)
{
	return safeText(bytes, size, 127);
}

HeaderVerdict checkHeader(const HeaderSnapshot &h, const Luid &obsAdapter, bool producerRunning)
{
	if (h.magic == 0) {
		return HeaderVerdict::NotReady;
	}
	if (h.magic != kMagic || h.version != kVersion) {
		return HeaderVerdict::Unknown;
	}
	if (h.latestSlot != kNoSlot && h.latestSlot >= kSlots) {
		return HeaderVerdict::Unknown;
	}
	if (h.producerAlive == 0 || !producerRunning) {
		return HeaderVerdict::ProducerGone;
	}
	// The size alone says whether objects exist. The fork writes its header with width = height = 0 and the format
	// already R8G8B8A8_UNORM ("always", SharedTextureOutput::start()) and keeps it so until the first frame's objects:
	// while the Veyra window holds the device, while the capture starts, and on a failure before any frame.
	if (h.width == 0 && h.height == 0) {
		// Nothing can be published without objects; a format the fork never writes is not its header.
		const bool knownFormat = h.dxgiFormat == 0 || h.dxgiFormat == kFormatR8G8B8A8Unorm;
		return h.latestSlot == kNoSlot && knownFormat ? HeaderVerdict::NoObjects : HeaderVerdict::Unknown;
	}
	if (h.width == 0 || h.height == 0 || h.width > kMaxSide || h.height > kMaxSide ||
	    h.dxgiFormat != kFormatR8G8B8A8Unorm) {
		return HeaderVerdict::Unknown;
	}
	if (!h.adapter.zero() && h.adapter != obsAdapter) {
		return HeaderVerdict::AdapterMismatch;
	}
	return HeaderVerdict::Ready;
}

CheckedHeader readCheckedHeader(const std::function<HeaderSnapshot()> &read, const Luid &obsAdapter,
				const std::function<bool(uint32_t)> &running)
{
	auto once = [&]() {
		CheckedHeader c;
		c.snapshot = read();
		const bool alive = c.snapshot.producerAlive != 0 && running && running(c.snapshot.producerAlive);
		c.verdict = checkHeader(c.snapshot, obsAdapter, alive);
		return c;
	};
	CheckedHeader first = once();
	if (first.verdict != HeaderVerdict::Unknown && first.verdict != HeaderVerdict::AdapterMismatch) {
		return first;
	}
	CheckedHeader second = once();
	if (second.verdict == first.verdict) {
		return second;
	}
	second.verdict = HeaderVerdict::NotReady; // a torn read: this step shows and changes nothing
	return second;
}

// ---- FrameTimer -----------------------------------------------------------------------------------------------------

void FrameTimer::frameCopied(int64_t nowMs)
{
	haveFrame_ = true;
	lastFrame_ = nowMs;
	lostAt_ = kNever;
}

void FrameTimer::producerLost(int64_t nowMs)
{
	if (lostAt_ == kNever) {
		lostAt_ = nowMs;
	}
}

void FrameTimer::reset()
{
	haveFrame_ = false;
	lastFrame_ = kNever;
	lostAt_ = kNever;
	lastTry_ = kNever;
}

Display FrameTimer::display(int64_t nowMs) const
{
	if (!haveFrame_) {
		return Display::Status;
	}
	// Stale since: the producer's loss, or 500 ms after the last frame, whichever came first.
	int64_t staleSince = lastFrame_ + kStaleMs;
	if (lostAt_ != kNever && lostAt_ < staleSince) {
		staleSince = lostAt_;
	}
	if (nowMs < staleSince) {
		return Display::Frame;
	}
	return nowMs - staleSince < kStatusAfterMs ? Display::LastFrame : Display::Status;
}

bool FrameTimer::shouldTryOpen(int64_t nowMs)
{
	if (lastTry_ != kNever && nowMs - lastTry_ < kRetryOpenMs) {
		return false;
	}
	lastTry_ = nowMs;
	return true;
}

// ---- Text -----------------------------------------------------------------------------------------------------------

GpuVendorId vendorFromPciId(uint32_t vendorId)
{
	switch (vendorId) {
	case 0x10DE:
		return GpuVendorId::Nvidia;
	case 0x1002:
	case 0x1022:
		return GpuVendorId::Amd;
	case 0x8086:
		return GpuVendorId::Intel;
	default:
		return GpuVendorId::Unknown;
	}
}

std::string wordRuntimeNote(std::string_view text, GpuVendorId vendor)
{
	static constexpr std::string_view kOpen = " (not in the Veyra install: ";
	static constexpr std::string_view kClose = " runtimes)";
	if (text.size() < kClose.size() || text.substr(text.size() - kClose.size()) != kClose) {
		return std::string(text);
	}
	const std::size_t open = text.rfind(kOpen);
	if (open == std::string_view::npos) {
		return std::string(text);
	}
	const std::string_view list = text.substr(open + kOpen.size(), text.size() - kClose.size() - open - kOpen.size());
	// The exe's list: family names joined by ", " (veyra-fork HeadlessControl.cpp missingRuntimeNames).
	std::vector<std::string_view> families;
	for (std::size_t at = 0; at <= list.size();) {
		const std::size_t comma = list.find(", ", at);
		const std::string_view name = list.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at);
		if (name != "NVIDIA" && name != "AMD" && name != "Intel") {
			return std::string(text); // not the exe's note
		}
		families.push_back(name);
		if (comma == std::string_view::npos) {
			break;
		}
		at = comma + 2;
	}
	std::string_view own;
	std::string_view plain;
	switch (vendor) {
	case GpuVendorId::Nvidia:
		own = "NVIDIA";
		plain = " (your Veyra install has no NVIDIA runtimes for this graphics card; install Veyra's NVIDIA edition)";
		break;
	case GpuVendorId::Amd:
		own = "AMD";
		plain = " (your Veyra install has no AMD FidelityFX runtimes for this graphics card)";
		break;
	case GpuVendorId::Intel:
		own = "Intel";
		plain = " (your Veyra install has no Intel XeSS runtimes for this graphics card)";
		break;
	case GpuVendorId::Unknown:
		break;
	}
	std::string out(text.substr(0, open));
	if (!own.empty() && std::find(families.begin(), families.end(), own) != families.end()) {
		out += plain;
	}
	return out;
}

bool verdictLive(HeaderVerdict v)
{
	return v == HeaderVerdict::NoObjects || v == HeaderVerdict::Ready;
}

void setHeaderInputs(StatusInputs &in, HeaderVerdict verdict, bool live, std::string headerText)
{
	in.adapterMismatch = verdict == HeaderVerdict::AdapterMismatch;
	in.unknownHeader = verdict == HeaderVerdict::Unknown;
	in.headerLive = live;
	in.producerGone = verdict == HeaderVerdict::ProducerGone;
	in.headerText = std::move(headerText);
}

std::string statusFrameText(const StatusInputs &in)
{
	if (in.needsD3D11) {
		return kTextNeedsD3D11;
	}
	if (in.resting) {
		return kTextResting;
	}
	if (in.adapterMismatch) {
		return kTextDifferentGpu;
	}
	if (in.unknownHeader) {
		return kTextUnknownHeader;
	}
	if (in.headerLive) {
		return in.headerText.empty() ? std::string(kTextStopped) : wordRuntimeNote(in.headerText, in.vendor);
	}
	switch (in.child) {
	case ChildState::NoInstall:
		return kTextInstall;
	case ChildState::NoExe:
		return kTextNoExe;
	case ChildState::Starting:
		return kTextStarting;
	case ChildState::Failed:
		return in.childText.empty() ? std::string(kTextStopped) : in.childText;
	case ChildState::Ready:
		// Running, and its header not open yet; or it just went away, before the bridge saw it end.
		return in.producerGone ? kTextStopped : kTextStarting;
	case ChildState::ReadyElsewhere:
		return in.producerGone ? kTextStopped : kTextRunningElsewhere;
	default:
		return kTextStopped;
	}
}

} // namespace cf::veyra
