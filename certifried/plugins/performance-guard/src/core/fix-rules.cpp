#include "fix-rules.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace cf::guard {

namespace {

struct FixInfo {
	FixId fix;
	const char *id;
	bool liveSafe;
	// Final review I1 (spec 8): what auto mode may do by itself while live: lower the bitrate and hide the sources the
	// person marked optional. browser_fps_cap is live-safe for a person's own Apply, but it reloads every overlay and
	// changes sources nobody marked optional, so auto mode never applies it.
	bool autoAllowed;
	const char *title;
	const char *explanation;
};

// The ids are the fix ids findings carry (findings.hpp kFix*).
const FixInfo kFixTable[] = {
	{FixId::LowerBitrate10, "lower_bitrate_10", true, true, "Lower the stream bitrate by 10%",
	 "Sends a little less data, which helps when the encoder or the connection cannot keep up."},
	{FixId::HideOptionalSources, "hide_optional_sources", true, true, "Hide optional sources",
	 "Hides the sources you marked \"Optional when the PC is struggling\" until you undo it."},
	{FixId::BrowserFpsCap, "browser_fps_cap", true, false, "Cap browser sources at 30 fps",
	 "Browser overlays draw at most 30 frames a second and stop while hidden; each reloads once."},
	{FixId::SwitchEncoder, "switch_encoder", false, false, "Use the graphics card's encoder",
	 "Moves the stream from x264 on the processor to the graphics card's H.264 encoder."},
	{FixId::LowerOutputRes, "lower_output_res", false, false, "Lower the output resolution one step",
	 "Streams and records at the next smaller size (for example 1080p to 936p), which is lighter to draw and encode."},
	{FixId::LowerFps, "lower_fps", false, false, "Lower the frame rate",
	 "Halves a high frame rate (for example 60 to 30), which halves the work per second."},
};

const FixInfo &info(FixId fix)
{
	for (const FixInfo &i : kFixTable) {
		if (i.fix == fix) {
			return i;
		}
	}
	return kFixTable[0]; // unreachable for valid enum values
}

bool equalsNoCase(std::string_view a, std::string_view b)
{
	if (a.size() != b.size()) {
		return false;
	}
	for (size_t i = 0; i < a.size(); ++i) {
		if (std::toupper(static_cast<unsigned char>(a[i])) != std::toupper(static_cast<unsigned char>(b[i]))) {
			return false;
		}
	}
	return true;
}

bool contains(const std::vector<FixId> &v, FixId f)
{
	return std::find(v.begin(), v.end(), f) != v.end();
}

} // namespace

const char *fixId(FixId fix)
{
	return info(fix).id;
}

std::optional<FixId> fixFromId(std::string_view id)
{
	for (const FixInfo &i : kFixTable) {
		if (id == i.id) {
			return i.fix;
		}
	}
	return std::nullopt;
}

bool isLiveSafe(FixId fix)
{
	return info(fix).liveSafe;
}

bool isAutoAllowed(FixId fix)
{
	return info(fix).liveSafe && info(fix).autoAllowed;
}

bool canApply(FixId fix, bool live)
{
	return isLiveSafe(fix) || !live;
}

const char *fixTitle(FixId fix)
{
	return info(fix).title;
}

const char *fixExplanation(FixId fix)
{
	return info(fix).explanation;
}

FrontendBusy frontendBusyAnswer(bool frontendLoaded, bool procFound, bool procBusy)
{
	if (!frontendLoaded) {
		return {true, false};
	}
	if (!procFound) {
		return {true, true};
	}
	return {procBusy, false};
}

std::vector<FixId> fixesFor(const std::vector<Finding> &findings)
{
	std::vector<FixId> out;
	for (const Finding &f : findings) {
		for (const std::string &id : f.fixIds) {
			if (const auto fix = fixFromId(id); fix && !contains(out, *fix)) {
				out.push_back(*fix);
			}
		}
	}
	return out;
}

// ---- One step of each fix ---------------------------------------------------------------------------------------------

std::optional<int64_t> lowerBitrate10(int64_t kbps)
{
	if (kbps <= 0) {
		return std::nullopt;
	}
	// 90 % without overflow: (kbps / 10) * 9 + (kbps % 10) * 9 / 10.
	const int64_t lowered = (kbps / 10) * 9 + (kbps % 10) * 9 / 10;
	if (lowered < kMinBitrateKbps) {
		return std::nullopt;
	}
	return lowered;
}

bool bitrateControlled(std::string_view rc)
{
	if (rc.empty()) {
		return true;
	}
	for (const char *ok : {"CBR", "VBR", "ABR", "VBR_LAT", "HQCBR", "HQVBR"}) {
		if (equalsNoCase(rc, ok)) {
			return true;
		}
	}
	return false;
}

std::string bitrateDetail(int64_t kbps, int64_t next, bool recordingShares)
{
	return std::to_string(kbps) + " -> " + std::to_string(next) + " kbps." +
	       (recordingShares ? kBitrateSharedNote : "");
}

std::string bitrateAppliedMessage(int64_t kbps, int64_t next, bool recordingShares)
{
	return "The stream bitrate is now " + std::to_string(next) + " kbps (was " + std::to_string(kbps) + ")." +
	       (recordingShares ? kBitrateSharedNote : "");
}

std::optional<Resolution> lowerOutputResolution(Resolution base, Resolution current)
{
	if (base.width == 0 || base.height == 0 || current.width == 0 || current.height == 0) {
		return std::nullopt;
	}
	static const uint32_t kLadder[] = {1440, 1080, 936, 720};
	for (uint32_t h : kLadder) {
		if (h < current.height) {
			const uint64_t w = static_cast<uint64_t>(base.width) * h / base.height;
			const uint64_t w4 = (w + 2) / 4 * 4; // nearest multiple of 4
			if (w4 == 0 || w4 > 16384) {
				return std::nullopt;
			}
			return Resolution{static_cast<uint32_t>(w4), h};
		}
	}
	return std::nullopt;
}

std::optional<Fps> lowerFps(Fps cur)
{
	if (cur.num == 0 || cur.den == 0) {
		return std::nullopt;
	}
	const uint64_t num = cur.num, den = cur.den;
	if (num >= 50 * den) {
		if (num % 2 == 0) {
			return Fps{cur.num / 2, cur.den};
		}
		if (den <= 0x7fffffffu) {
			return Fps{cur.num, cur.den * 2};
		}
		return std::nullopt;
	}
	if (num > 30 * den) {
		return Fps{30, 1};
	}
	return std::nullopt;
}

namespace {

struct EncoderNames {
	Encoder encoder;
	const char *simple;
	const char *display;
	std::vector<const char *> advancedIds; // OBS 33.0.3 ids, preferred first
};

const std::vector<EncoderNames> &encoderNames()
{
	static const std::vector<EncoderNames> names = {
		{Encoder::NvencH264, "nvenc", "NVIDIA NVENC H.264", {"obs_nvenc_h264_tex", "jim_nvenc", "ffmpeg_nvenc"}},
		{Encoder::AmfH264, "amd", "AMD AMF H.264", {"h264_texture_amf"}},
		{Encoder::QsvH264, "qsv", "Intel Quick Sync H.264", {"obs_qsv11_v2"}},
	};
	return names;
}

} // namespace

std::optional<std::string> switchEncoderTarget(bool advancedMode, std::string_view current, Encoder recommended,
					       const std::vector<std::string> &registeredIds)
{
	const EncoderNames *names = nullptr;
	for (const EncoderNames &n : encoderNames()) {
		if (n.encoder == recommended) {
			names = &n;
		}
	}
	if (!names) {
		return std::nullopt; // x264, HEVC, AV1: nothing to switch to (R34)
	}
	if (!advancedMode) {
		if (current != "x264" && current != "x264_lowcpu") {
			return std::nullopt;
		}
		return std::string(names->simple);
	}
	if (current != "obs_x264") {
		return std::nullopt;
	}
	for (const char *id : names->advancedIds) {
		if (std::find(registeredIds.begin(), registeredIds.end(), id) != registeredIds.end()) {
			return std::string(id);
		}
	}
	return std::nullopt;
}

const char *encoderDisplayName(Encoder e)
{
	for (const EncoderNames &n : encoderNames()) {
		if (n.encoder == e) {
			return n.display;
		}
	}
	return encoderId(e);
}

std::optional<BrowserFps> browserCap(const BrowserFps &cur, double obsFps)
{
	BrowserFps next = cur;
	const bool fast = cur.fpsCustom ? cur.fps > kBrowserCapFps
					: !(std::isfinite(obsFps) && obsFps <= kBrowserCapFps + 0.01);
	if (fast) {
		next.fpsCustom = true;
		next.fps = kBrowserCapFps;
	}
	next.shutdown = true;
	if (next == cur) {
		return std::nullopt;
	}
	return next;
}

// ---- Notices ----------------------------------------------------------------------------------------------------------

bool NoticeLimiter::allow(const std::string &id, double now)
{
	if (!std::isfinite(now)) {
		return false;
	}
	const auto it = last_.find(id);
	if (it != last_.end()) {
		if (now < it->second || now - it->second < kIntervalSeconds) {
			return false;
		}
		it->second = now;
		return true;
	}
	while (last_.size() >= kMaxIds) {
		auto oldest = last_.begin();
		for (auto i = last_.begin(); i != last_.end(); ++i) {
			if (i->second < oldest->second) {
				oldest = i;
			}
		}
		last_.erase(oldest);
	}
	last_.emplace(id, now);
	return true;
}

// ---- Auto mode --------------------------------------------------------------------------------------------------------

void AutoMode::enable()
{
	enabled_ = true;
	problemSince_.reset();
	cleanSince_.reset();
}

std::vector<AutoMode::Action> AutoMode::disable()
{
	enabled_ = false;
	std::vector<Action> out;
	for (auto it = applied_.rbegin(); it != applied_.rend(); ++it) {
		out.push_back({Action::Kind::Revert, *it});
	}
	applied_.clear();
	failed_.clear();
	problemSince_.reset();
	cleanSince_.reset();
	lastStep_.reset();
	return out;
}

std::vector<AutoMode::Action> AutoMode::tick(double now, bool live, const std::vector<Finding> &findings,
					     const std::function<bool(FixId)> &possible)
{
	std::vector<Action> out;
	if (!enabled_ || !std::isfinite(now)) {
		return out;
	}

	// Only warnings and criticals count (fix round 1, I3): an info finding such as many_browser_sources is no
	// performance problem, so it never makes auto mode step and does not keep its fixes in place.
	std::vector<Finding> problems;
	for (const Finding &f : findings) {
		if (f.severity != Severity::Info) {
			problems.push_back(f);
		}
	}

	if (live && !problems.empty()) {
		cleanSince_.reset();
		if (!problemSince_ || now < *problemSince_) {
			problemSince_ = now;
		}
		const bool lasted = now - *problemSince_ >= kStepSeconds;
		const bool spaced = !lastStep_ || now < *lastStep_ || now - *lastStep_ >= kStepSeconds;
		if (lasted && spaced) {
			for (FixId fix : fixesFor(problems)) {
				if (!isAutoAllowed(fix) || contains(applied_, fix) || contains(failed_, fix)) {
					continue;
				}
				if (possible && !possible(fix)) {
					continue;
				}
				applied_.push_back(fix);
				lastStep_ = now;
				out.push_back({Action::Kind::Apply, fix});
				break;
			}
		}
		return out;
	}

	// Clean: no finding while live, or not live at all.
	problemSince_.reset();
	failed_.clear();
	if (applied_.empty()) {
		cleanSince_.reset();
		return out;
	}
	if (!cleanSince_ || now < *cleanSince_) {
		cleanSince_ = now;
	}
	if (now - *cleanSince_ >= kCleanSeconds) {
		for (auto it = applied_.rbegin(); it != applied_.rend(); ++it) {
			out.push_back({Action::Kind::Revert, *it});
		}
		applied_.clear();
		cleanSince_.reset();
	}
	return out;
}

void AutoMode::forget(FixId fix, bool failed)
{
	applied_.erase(std::remove(applied_.begin(), applied_.end(), fix), applied_.end());
	if (failed && !contains(failed_, fix)) {
		failed_.push_back(fix);
	}
}

// ---- Status line ------------------------------------------------------------------------------------------------------

StatusLevel statusLevel(const std::vector<Finding> &findings)
{
	StatusLevel level = StatusLevel::Green;
	for (const Finding &f : findings) {
		if (f.severity == Severity::Critical) {
			return StatusLevel::Red;
		}
		if (f.severity == Severity::Warning) {
			level = StatusLevel::Amber;
		}
	}
	return level;
}

bool losingFrames(const std::vector<Finding> &findings)
{
	for (const Finding &f : findings) {
		if (f.severity != Severity::Info &&
		    (f.id == kFindRenderLag || f.id == kFindEncodeOverload || f.id == kFindNetworkDrop)) {
			return true;
		}
	}
	return false;
}

const char *statusText(const std::vector<Finding> &findings)
{
	switch (statusLevel(findings)) {
	case StatusLevel::Green:
		return "All good: no performance problems right now.";
	case StatusLevel::Amber:
		return losingFrames(findings) ? kStatusLosingFrames : "Something may hold the stream back. See below.";
	case StatusLevel::Red:
		return losingFrames(findings) ? kStatusLosingFrames : "Something needs attention now. See below.";
	}
	return "";
}

// ---- JSON -------------------------------------------------------------------------------------------------------------

namespace {

// Length of a valid UTF-8 sequence starting at s[i], or 0 (RFC 3629: no overlongs, no surrogates, max U+10FFFF).
size_t utf8Length(std::string_view s, size_t i)
{
	const auto b = [&](size_t k) {
		return static_cast<unsigned char>(s[k]);
	};
	const unsigned char c = b(i);
	const size_t left = s.size() - i;
	auto cont = [&](size_t k) {
		return k < s.size() && (b(k) & 0xC0) == 0x80;
	};
	if (c >= 0xC2 && c <= 0xDF) {
		return left >= 2 && cont(i + 1) ? 2 : 0;
	}
	if (c >= 0xE0 && c <= 0xEF) {
		if (left < 3 || !cont(i + 1) || !cont(i + 2)) {
			return 0;
		}
		if (c == 0xE0 && b(i + 1) < 0xA0) {
			return 0; // overlong
		}
		if (c == 0xED && b(i + 1) > 0x9F) {
			return 0; // surrogate
		}
		return 3;
	}
	if (c >= 0xF0 && c <= 0xF4) {
		if (left < 4 || !cont(i + 1) || !cont(i + 2) || !cont(i + 3)) {
			return 0;
		}
		if (c == 0xF0 && b(i + 1) < 0x90) {
			return 0; // overlong
		}
		if (c == 0xF4 && b(i + 1) > 0x8F) {
			return 0; // above U+10FFFF
		}
		return 4;
	}
	return 0;
}

std::string number(uint64_t v)
{
	return std::to_string(v);
}

} // namespace

std::string jsonString(std::string_view s)
{
	std::string out;
	out.reserve(s.size() + 2);
	out += '"';
	for (size_t i = 0; i < s.size();) {
		const unsigned char c = static_cast<unsigned char>(s[i]);
		if (c < 0x80) {
			switch (c) {
			case '"':
				out += "\\\"";
				break;
			case '\\':
				out += "\\\\";
				break;
			case '\n':
				out += "\\n";
				break;
			case '\r':
				out += "\\r";
				break;
			case '\t':
				out += "\\t";
				break;
			default:
				if (c < 0x20 || c == 0x7F) {
					char buf[8];
					std::snprintf(buf, sizeof buf, "\\u%04x", c);
					out += buf;
				} else {
					out += static_cast<char>(c);
				}
			}
			++i;
			continue;
		}
		const size_t n = utf8Length(s, i);
		if (n == 0) {
			out += "\\ufffd";
			++i;
		} else {
			out.append(s.substr(i, n));
			i += n;
		}
	}
	out += '"';
	return out;
}

std::string recommendationJson(const std::optional<Recommendation> &r)
{
	if (!r) {
		return "{\"recommendation\":null}";
	}
	std::string j = "{\"tier\":" + number(static_cast<uint64_t>(r->tier < 0 ? 0 : r->tier));
	j += ",\"encoder\":" + jsonString(encoderId(r->encoder));
	j += ",\"canvas\":[" + number(r->canvasWidth) + "," + number(r->canvasHeight) + "]";
	j += ",\"output\":[" + number(r->outputWidth) + "," + number(r->outputHeight) + "]";
	j += ",\"fps\":" + number(r->fps);
	j += ",\"downscaleFilter\":" + jsonString(filterId(r->downscaleFilter));
	j += ",\"bitrateKbps\":" + number(r->bitrateKbps);
	j += ",\"reasons\":[";
	for (size_t i = 0; i < r->reasons.size(); ++i) {
		if (i) {
			j += ',';
		}
		j += jsonString(r->reasons[i]);
	}
	return j + "]}";
}

std::string latestJson(const std::optional<PcFacts> &facts, const std::vector<Finding> &findings)
{
	std::string j = "{\"facts\":";
	if (!facts) {
		j += "null";
	} else {
		j += "{\"gpuVendor\":" + jsonString(vendorId(facts->gpuVendor));
		j += ",\"gpuName\":" + jsonString(facts->gpuName);
		j += ",\"vramMB\":" + number(facts->vramMB);
		j += ",\"cpuCores\":" + number(facts->cpuCores);
		j += ",\"cpuThreads\":" + number(facts->cpuThreads);
		j += ",\"ramMB\":" + number(facts->ramMB);
		j += ",\"encoders\":[";
		bool first = true;
		for (Encoder e : facts->encoders) {
			if (!first) {
				j += ',';
			}
			first = false;
			j += jsonString(encoderId(e));
		}
		j += "]}";
	}
	j += ",\"findings\":[";
	for (size_t i = 0; i < findings.size(); ++i) {
		const Finding &f = findings[i];
		if (i) {
			j += ',';
		}
		j += "{\"id\":" + jsonString(f.id);
		j += ",\"severity\":" + jsonString(severityId(f.severity));
		j += ",\"text\":" + jsonString(f.text);
		j += ",\"fixIds\":[";
		for (size_t k = 0; k < f.fixIds.size(); ++k) {
			if (k) {
				j += ',';
			}
			j += jsonString(f.fixIds[k]);
		}
		j += "]}";
	}
	j += "]}";
	return j;
}

} // namespace cf::guard
