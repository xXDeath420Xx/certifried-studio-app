#pragma once

// The pure rules of Studio's native sound output (Task 2.10, audio/sound-player.hpp): request shapes, which sources may
// be played, which Windows output device a sound goes to, the engine's session cookie, and the float mix.
//
// No libobs, no Windows: unit tested in tests/sound-rules-test.cpp.

#include "audio/tones.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace cf {

// Today's sound.error reasons (audio.js): the only ones the bridge sends.
constexpr const char *kSoundMissing = "unsupported_or_missing_file";
constexpr const char *kSoundNetwork = "network_error";
constexpr const char *kSoundDecode = "decode_error";
constexpr const char *kSoundPlayback = "playback_error";

// Memory. A sound file from studio-engine is at most kMaxSoundFileBytes; every engine fetch in flight, every
// fetched file still being decoded and every sound's decoded audio together stay within kSoundBudgetBytes. Over either:
// unsupported_or_missing_file.
constexpr std::size_t kMaxSoundFileBytes = 64u * 1024 * 1024;
constexpr std::size_t kSoundBudgetBytes = 256u * 1024 * 1024;

// The input a decoder accepts: 8000..384000 Hz and 1..32 channels (anything else could make the resampler's output
// enormous: one second at 1 Hz is 48000 output frames per input frame). A rate or channel count of 0 (not known yet) is
// checked again on every decoded frame.
constexpr int kMinInputRate = 8000;
constexpr int kMaxInputRate = 384000;
constexpr int kMaxInputChannels = 32;
bool soundInputOk(int rate, int channels, bool allowUnknown);

// Output frames at `outRate` that `inFrames` input frames at `inRate` make, rounded up (plus the resampler's few frames of
// delay, which callers allow for). inRate <= 0 is treated as the slowest allowed rate.
long long projectedOutFrames(long long inFrames, int inRate, int outRate);

// A thread-safe byte budget shared by every sound.
class SoundBudget {
public:
	explicit SoundBudget(std::size_t total) : total_(total) {}
	// Takes n bytes, or nothing (false) when that would go over the total.
	bool take(std::size_t n);
	void give(std::size_t n);
	std::size_t used() const;
	std::size_t total() const { return total_; }

private:
	const std::size_t total_;
	mutable std::mutex m_;
	std::size_t used_ = 0;
};

// One sound's share of a budget, given back when it is released or destroyed. Not thread-safe itself (one owner).
class BudgetHold {
public:
	BudgetHold() = default;
	explicit BudgetHold(std::shared_ptr<SoundBudget> budget) : budget_(std::move(budget)) {}
	~BudgetHold() { release(); }
	BudgetHold(const BudgetHold &) = delete;
	BudgetHold &operator=(const BudgetHold &) = delete;
	BudgetHold(BudgetHold &&other) noexcept : budget_(std::move(other.budget_)), held_(other.held_)
	{
		other.held_ = 0;
	}
	BudgetHold &operator=(BudgetHold &&other) noexcept
	{
		if (this != &other) {
			release();
			budget_ = std::move(other.budget_);
			held_ = other.held_;
			other.held_ = 0;
		}
		return *this;
	}

	// Holds `bytes` in all (more is taken, less is given back). False, holding what it held before, when the budget has
	// no room.
	bool holdTotal(std::size_t bytes);
	void release();
	std::size_t held() const { return held_; }

private:
	std::shared_ptr<SoundBudget> budget_;
	std::size_t held_ = 0;
};

// Sounds playing (or loading) at once. Studio allows 10 overlapping sounds plus its queued one (sound.js MAX_OVERLAP);
// this is the bridge's own ceiling above that. A sound over it is answered with sound.error playback_error.
constexpr std::size_t kMaxSounds = 16;

struct SoundPlay {
	std::string id;
	std::string src;
	float volume = 0;               // linear 0..1 (audio.js: Number(volume) || 0, clamped)
	std::string sinkId = "default"; // an endpoint id, "default" or "communications"
	std::string sinkLabel;          // the saved device's name ("" for none)
};

// sound.play {id, src, volume, sinkId, sinkLabel?}: id a string of 1..128 bytes; src a string of 1..8192 bytes; volume
// a number (absent or null is 0; NaN 0; clamped to 0..1); sinkId and sinkLabel strings of at most 512 bytes, or absent
// or null ("default" and ""). Returns "" when good, else why not (the reply is bad_params).
std::string parseSoundPlay(const nlohmann::json &params, SoundPlay &out);

// sound.stop {id|null}: a string id, or null / absent for every sound.
std::string parseSoundStop(const nlohmann::json &params, std::optional<std::string> &id);

// sound.tone {kind, sinkId?, sinkLabel?}.
std::string parseSoundTone(const nlohmann::json &params, ToneKind &kind, std::string &sinkId, std::string &sinkLabel);

enum class SoundSource {
	Remote,  // https://<host>... : fetched by FFmpeg's own https (Schannel, certificate checked)
	Engine,  // http://127.0.0.1:<the engine's port>/sounds/<name>[?from=dashboard] : studio-engine's page server
	Refused, // anything else (file://, http to elsewhere, another port, control characters, ...)
};
SoundSource classifySoundSource(const std::string &src, int enginePort);

// The path and query of an Engine source ("/sounds/<name>[?...]"), or "" when it is not one.
std::string enginePath(const std::string &src, int enginePort);

// An active Windows render endpoint.
struct Endpoint {
	std::string id;    // IMMDevice::GetId
	std::string label; // PKEY_Device_FriendlyName
};

// Which endpoint a sound goes to: sinkId "" or "default" is the default console device; "communications" the default
// communications device; an id in the list is that device; else the first device whose name is exactly sinkLabel
// (non-empty); else the default device (`fellBack` true).
struct EndpointChoice {
	enum class Role { Console, Communications, Device } role = Role::Console;
	std::string id; // Device only
	bool fellBack = false;
};
EndpointChoice pickEndpoint(const std::vector<Endpoint> &active, const std::string &sinkId,
			    const std::string &sinkLabel);

// sound.devices's answer: [{id:'default', label:'Default'}, ...the active endpoints as {id, label}].
nlohmann::json deviceList(const std::vector<Endpoint> &active);

// The session value from one Set-Cookie header of the engine's GET /auth: "cf_t_<port>=<value>; ...". "" unless the
// name is exactly cf_t_<port> and the value is 16..256 of [A-Za-z0-9_-].
std::string sessionFromSetCookie(const std::string &header, int port);

// acc[i] += src[i] * gain for n samples; then clampSamples keeps every sample in -1..1 (NaN becomes 0).
void mixAdd(float *acc, const float *src, std::size_t n, float gain);
void clampSamples(float *samples, std::size_t n);

} // namespace cf
