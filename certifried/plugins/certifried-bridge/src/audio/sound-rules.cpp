#include "audio/sound-rules.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace cf {

using nlohmann::json;

namespace {

constexpr std::size_t kMaxId = 128;
constexpr std::size_t kMaxSrc = 8192;
constexpr std::size_t kMaxSink = 512;

// A string field that may be absent or null (then `fallback`); else a string of at most `max` bytes.
bool optionalString(const json &params, const char *key, std::size_t max, const std::string &fallback, std::string &out)
{
	const auto it = params.find(key);
	if (it == params.end() || it->is_null()) {
		out = fallback;
		return true;
	}
	if (!it->is_string()) {
		return false;
	}
	const std::string &s = it->get_ref<const std::string &>();
	if (s.size() > max) {
		return false;
	}
	out = s;
	return true;
}

bool hasPrefixNoCase(const std::string &s, const char *prefix)
{
	std::size_t i = 0;
	for (; prefix[i]; ++i) {
		if (i >= s.size() || std::tolower((unsigned char)s[i]) != prefix[i]) {
			return false;
		}
	}
	return true;
}

// Printable ASCII without spaces or quotes; anything else (control characters, NUL, DEL, spaces, bytes >= 0x80) is never
// sent on (the engine percent-encodes names; a real https address is ASCII too).
bool plainUrlText(const std::string &s)
{
	return std::all_of(s.begin(), s.end(), [](char ch) {
		const unsigned char c = (unsigned char)ch;
		return c > 0x20 && c < 0x7f && c != '"';
	});
}

bool sessionChar(char ch)
{
	const unsigned char c = (unsigned char)ch;
	return std::isalnum(c) || c == '_' || c == '-';
}

std::string trim(const std::string &s)
{
	const auto b = s.find_first_not_of(' ');
	if (b == std::string::npos) {
		return "";
	}
	const auto e = s.find_last_not_of(' ');
	return s.substr(b, e - b + 1);
}

} // namespace

std::string parseSoundPlay(const json &params, SoundPlay &out)
{
	if (!params.is_object()) {
		return "sound.play needs {id, src, volume, sinkId}";
	}
	const auto id = params.find("id");
	if (id == params.end() || !id->is_string() || id->get_ref<const std::string &>().empty() ||
	    id->get_ref<const std::string &>().size() > kMaxId) {
		return "id must be a string of 1 to 128 bytes";
	}
	const auto src = params.find("src");
	if (src == params.end() || !src->is_string() || src->get_ref<const std::string &>().empty() ||
	    src->get_ref<const std::string &>().size() > kMaxSrc) {
		return "src must be a string of 1 to 8192 bytes";
	}
	float volume = 0;
	const auto vol = params.find("volume");
	if (vol != params.end() && !vol->is_null()) {
		if (!vol->is_number()) {
			return "volume must be a number";
		}
		const double v = vol->get<double>();
		volume = std::isnan(v) ? 0.0f : (float)std::clamp(v, 0.0, 1.0);
	}
	std::string sinkId, sinkLabel;
	if (!optionalString(params, "sinkId", kMaxSink, "default", sinkId) ||
	    !optionalString(params, "sinkLabel", kMaxSink, "", sinkLabel)) {
		return "sinkId and sinkLabel must be strings of at most 512 bytes";
	}
	out.id = id->get<std::string>();
	out.src = src->get<std::string>();
	out.volume = volume;
	out.sinkId = sinkId.empty() ? "default" : sinkId;
	out.sinkLabel = sinkLabel;
	return "";
}

std::string parseSoundStop(const json &params, std::optional<std::string> &id)
{
	id.reset();
	if (params.is_null()) {
		return "";
	}
	if (!params.is_object()) {
		return "sound.stop needs {id} or {id: null}";
	}
	const auto it = params.find("id");
	if (it == params.end() || it->is_null()) {
		return "";
	}
	if (!it->is_string() || it->get_ref<const std::string &>().size() > kMaxId) {
		return "id must be a string of at most 128 bytes, or null";
	}
	id = it->get<std::string>();
	return "";
}

std::string parseSoundTone(const json &params, ToneKind &kind, std::string &sinkId, std::string &sinkLabel)
{
	if (!params.is_object()) {
		return "sound.tone needs {kind, sinkId}";
	}
	const auto k = params.find("kind");
	if (k == params.end() || !k->is_string() || !parseToneKind(k->get<std::string>(), kind)) {
		return "kind must be done, confirm or refused";
	}
	if (!optionalString(params, "sinkId", kMaxSink, "default", sinkId) ||
	    !optionalString(params, "sinkLabel", kMaxSink, "", sinkLabel)) {
		return "sinkId and sinkLabel must be strings of at most 512 bytes";
	}
	if (sinkId.empty()) {
		sinkId = "default";
	}
	return "";
}

std::string enginePath(const std::string &src, int enginePort)
{
	if (enginePort <= 0 || enginePort > 65535 || !plainUrlText(src)) {
		return "";
	}
	const std::string origin = "http://127.0.0.1:" + std::to_string(enginePort);
	const std::string prefix = origin + "/sounds/";
	if (src.compare(0, prefix.size(), prefix) != 0) {
		return "";
	}
	const std::string rest = src.substr(prefix.size());
	const std::size_t q = rest.find('?');
	const std::string name = rest.substr(0, q);
	const std::string query = q == std::string::npos ? "" : rest.substr(q);
	if (name.empty() || name.find_first_of("/\\#") != std::string::npos) {
		return "";
	}
	// The only query the engine adds (electron-shim.js soundSrc: a Dashboard-sounds file).
	if (!query.empty() && query != "?from=dashboard") {
		return "";
	}
	return src.substr(origin.size());
}

SoundSource classifySoundSource(const std::string &src, int enginePort)
{
	if (!enginePath(src, enginePort).empty()) {
		return SoundSource::Engine;
	}
	if (!plainUrlText(src) || !hasPrefixNoCase(src, "https://")) {
		return SoundSource::Refused;
	}
	const std::string rest = src.substr(8);
	const std::string authority = rest.substr(0, rest.find_first_of("/?#"));
	// A host is needed; credentials in the address are not sent anywhere.
	if (authority.empty() || authority.find('@') != std::string::npos || authority[0] == ':') {
		return SoundSource::Refused;
	}
	return SoundSource::Remote;
}

EndpointChoice pickEndpoint(const std::vector<Endpoint> &active, const std::string &sinkId,
			    const std::string &sinkLabel)
{
	EndpointChoice c;
	if (sinkId.empty() || sinkId == "default") {
		return c;
	}
	if (sinkId == "communications") {
		c.role = EndpointChoice::Role::Communications;
		return c;
	}
	auto it = std::find_if(active.begin(), active.end(), [&](const Endpoint &e) { return e.id == sinkId; });
	if (it == active.end() && !sinkLabel.empty()) {
		it = std::find_if(active.begin(), active.end(),
				  [&](const Endpoint &e) { return e.label == sinkLabel; });
	}
	if (it == active.end()) {
		c.fellBack = true;
		return c;
	}
	c.role = EndpointChoice::Role::Device;
	c.id = it->id;
	return c;
}

json deviceList(const std::vector<Endpoint> &active)
{
	json list = json::array();
	list.push_back({{"id", "default"}, {"label", "Default"}});
	for (const Endpoint &e : active) {
		list.push_back({{"id", e.id}, {"label", e.label}});
	}
	return list;
}

std::string sessionFromSetCookie(const std::string &header, int port)
{
	const std::string pair = trim(header.substr(0, header.find(';')));
	const std::string name = "cf_t_" + std::to_string(port) + "=";
	if (pair.compare(0, name.size(), name) != 0) {
		return "";
	}
	const std::string value = pair.substr(name.size());
	if (value.size() < 16 || value.size() > 256 || !std::all_of(value.begin(), value.end(), sessionChar)) {
		return "";
	}
	return value;
}

bool soundInputOk(int rate, int channels, bool allowUnknown)
{
	const bool rateOk = (rate >= kMinInputRate && rate <= kMaxInputRate) || (allowUnknown && rate == 0);
	const bool channelsOk = (channels >= 1 && channels <= kMaxInputChannels) || (allowUnknown && channels == 0);
	return rateOk && channelsOk;
}

long long projectedOutFrames(long long inFrames, int inRate, int outRate)
{
	if (inFrames <= 0 || outRate <= 0) {
		return 0;
	}
	const long long rate = inRate > 0 ? inRate : kMinInputRate;
	return (inFrames * outRate + rate - 1) / rate;
}

bool SoundBudget::take(std::size_t n)
{
	std::lock_guard<std::mutex> lock(m_);
	if (n > total_ - used_) {
		return false;
	}
	used_ += n;
	return true;
}

void SoundBudget::give(std::size_t n)
{
	std::lock_guard<std::mutex> lock(m_);
	used_ -= std::min(n, used_);
}

std::size_t SoundBudget::used() const
{
	std::lock_guard<std::mutex> lock(m_);
	return used_;
}

bool BudgetHold::holdTotal(std::size_t bytes)
{
	if (!budget_) {
		return false;
	}
	if (bytes > held_) {
		if (!budget_->take(bytes - held_)) {
			return false;
		}
	} else if (bytes < held_) {
		budget_->give(held_ - bytes);
	}
	held_ = bytes;
	return true;
}

void BudgetHold::release()
{
	if (budget_ && held_) {
		budget_->give(held_);
	}
	held_ = 0;
}

void mixAdd(float *acc, const float *src, std::size_t n, float gain)
{
	for (std::size_t i = 0; i < n; ++i) {
		acc[i] += src[i] * gain;
	}
}

void clampSamples(float *samples, std::size_t n)
{
	for (std::size_t i = 0; i < n; ++i) {
		const float s = samples[i];
		samples[i] = std::isnan(s) ? 0.0f : std::clamp(s, -1.0f, 1.0f);
	}
}

} // namespace cf
