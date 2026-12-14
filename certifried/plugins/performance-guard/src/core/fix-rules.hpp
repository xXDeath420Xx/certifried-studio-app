#pragma once

// The performance guard's fixes, as pure rules (Task 3.3): which fixes exist, which are live-safe, canApply(), the one-step
// values each fix sets, the notice limiter, auto mode, the dock's status line and the performance_guard_latest JSON. No
// OBS, no Qt, no Windows headers and no clock: the module (src/fixes.cpp, src/monitor.cpp, src/ui/) passes plain data and
// a monotonic time in seconds, so every rule here is unit tested (tests/fixes-test.cpp).

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "findings.hpp"
#include "pc-facts.hpp"
#include "tiers.hpp"

namespace cf::guard {

// ---- The fixes --------------------------------------------------------------------------------------------------------

// The six fixes, in the order the dock lists them. Their ids are the fix ids findings point at (findings.hpp kFix*);
// kFixCoolGpu and kFixCheckNetwork are advice only (the finding's text says what to do) and have no Fix.
enum class FixId { LowerBitrate10, HideOptionalSources, BrowserFpsCap, SwitchEncoder, LowerOutputRes, LowerFps };
inline constexpr FixId kAllFixes[] = {FixId::LowerBitrate10, FixId::HideOptionalSources, FixId::BrowserFpsCap,
				      FixId::SwitchEncoder,  FixId::LowerOutputRes,      FixId::LowerFps};

const char *fixId(FixId fix);
// Exact match on the id; anything else (advice ids, unknown text) is nullopt.
std::optional<FixId> fixFromId(std::string_view id);

// Live-safe fixes change nothing a running stream or recording depends on (lower_bitrate_10, hide_optional_sources,
// browser_fps_cap). The others change the profile's encoder or video settings and need the outputs stopped.
bool isLiveSafe(FixId fix);

// Final review I1 (spec 8: while live the guard by itself only adjusts the bitrate, hides the sources the person marked
// optional, and warns): the fixes auto mode may apply, lower_bitrate_10 and hide_optional_sources. browser_fps_cap stays
// live-safe for the person's own Apply, but auto mode never applies it (every overlay reloads, and it changes sources
// nobody marked optional).
bool isAutoAllowed(FixId fix);

// The brief's rule: a fix that is not live-safe is never applied while live. `live` is the caller's "an output is
// running" (at least obs_frontend_streaming_active() || obs_frontend_recording_active()).
bool canApply(FixId fix, bool live);

// Text for the dock: the button label and the one-line explanation under it.
const char *fixTitle(FixId fix);
const char *fixExplanation(FixId fix);
inline constexpr const char *kAvailableAfterStop = "Available after you stop.";

// The frontend's own "busy" word (proc certifried_frontend_busy, rule G01). The frontend registers the proc in
// InitPrimitives, after the modules load, so before OBS_FRONTEND_EVENT_FINISHED_LOADING it is not asked at all: busy,
// and no warning (final review m2: the old warning at every start was false). After that, a missing proc is busy and
// worth one warning (a frontend built without G01).
struct FrontendBusy {
	bool busy = true;
	bool warnMissing = false;
};
FrontendBusy frontendBusyAnswer(bool frontendLoaded, bool procFound, bool procBusy);

// The concrete fixes the findings point at, de-duplicated, in finding order then each finding's fixIds order.
std::vector<FixId> fixesFor(const std::vector<Finding> &findings);

// ---- One step of each fix ---------------------------------------------------------------------------------------------

// lower_bitrate_10: 90 % of the current bitrate, rounded down. nullopt when the bitrate is not positive or the result
// would be below kMinBitrateKbps (the stream would look worse than the problem it solves).
inline constexpr int64_t kMinBitrateKbps = 500;
std::optional<int64_t> lowerBitrate10(int64_t kbps);
// The encoder's rate control uses its "bitrate" setting (CBR, VBR, ABR and the AMF variants), compared without case.
// An empty value counts as bitrate-controlled (x264's default is CBR). CQP, CRF, ICQ, lossless and the like are not.
bool bitrateControlled(std::string_view rateControl);
// Final review m10: the dock's detail and the result line of lower_bitrate_10. When the recording shares the stream's
// video encoder (Simple output mode, recording quality "Same as stream"), spec 8 allows lowering it, but the person is
// told: both texts end with kBitrateSharedNote.
inline constexpr const char *kBitrateSharedNote = " The recording uses the same encoder, so it is lowered too.";
std::string bitrateDetail(int64_t kbps, int64_t next, bool recordingShares);
std::string bitrateAppliedMessage(int64_t kbps, int64_t next, bool recordingShares);

struct Resolution {
	uint32_t width = 0, height = 0;
	bool operator==(const Resolution &o) const { return width == o.width && height == o.height; }
};
// lower_output_res: the next height below the current output height on the ladder 1440, 1080, 936, 720, never below
// 720, with the canvas (base) aspect ratio and the width rounded to a multiple of 4 (what OBS's own resize does).
// nullopt when base or current is empty, or the current output is already 720 high or lower.
std::optional<Resolution> lowerOutputResolution(Resolution base, Resolution current);

struct Fps {
	uint32_t num = 0, den = 0;
	bool operator==(const Fps &o) const { return num == o.num && den == o.den; }
};
// lower_fps: 50 fps or more is halved (60 -> 30, 59.94 -> 29.97, 120 -> 60), above 30 becomes 30, 30 or less is
// nullopt. A zero numerator or denominator is nullopt.
std::optional<Fps> lowerFps(Fps current);

// switch_encoder (ruling R34): the profile's stream encoder setting moves from x264 to the recommended H.264 hardware
// encoder. Simple output mode keeps OBS's short names in SimpleOutput/StreamEncoder ("x264", "x264_lowcpu" ->
// "nvenc", "amd", "qsv"); Advanced mode keeps an encoder type id in AdvOut/Encoder ("obs_x264" -> the first of
// `registeredIds` that is a known OBS id of the recommended encoder: obs_nvenc_h264_tex, jim_nvenc, ffmpeg_nvenc;
// h264_texture_amf; obs_qsv11_v2). nullopt when the current encoder is not x264, the recommendation is not a hardware
// H.264 encoder, or (Advanced) none of its ids is registered.
std::optional<std::string> switchEncoderTarget(bool advancedMode, std::string_view currentEncoder, Encoder recommended,
					       const std::vector<std::string> &registeredIds = {});
// The simple-mode name ("nvenc") or display name of a hardware H.264 encoder, for the dock's explanation.
const char *encoderDisplayName(Encoder e);

// browser_fps_cap: a browser source's frame-rate settings (obs-browser: fps_custom, fps, shutdown).
struct BrowserFps {
	bool fpsCustom = false;
	int64_t fps = 30;
	bool shutdown = false;
	bool operator==(const BrowserFps &o) const
	{
		return fpsCustom == o.fpsCustom && fps == o.fps && shutdown == o.shutdown;
	}
};
inline constexpr int64_t kBrowserCapFps = 30;
// The capped settings: 30 fps (as a custom frame rate) and "shut down when not visible". nullopt when the source
// already renders at 30 fps or less (a custom rate <= 30, or OBS's own rate <= 30) and already shuts down.
std::optional<BrowserFps> browserCap(const BrowserFps &current, double obsFps);

// ---- Notices ----------------------------------------------------------------------------------------------------------

// One notice per finding id per 10 minutes. Bounded: at most kMaxIds ids are remembered (the oldest is forgotten).
class NoticeLimiter {
public:
	static constexpr double kIntervalSeconds = 600.0;
	static constexpr size_t kMaxIds = 64;
	// True (and remembered) when this id has not been allowed in the last 10 minutes. A time that is not finite or goes
	// backwards for this id is refused.
	bool allow(const std::string &findingId, double nowSeconds);

private:
	std::map<std::string, double> last_;
};

// ---- Auto mode --------------------------------------------------------------------------------------------------------

// Opt-in (Tools > Performance guard > Auto-fix while live, default off). Applies only isAutoAllowed fixes (lower the
// bitrate, hide optional sources; final review I1), one step per 30 s
// while a warning or critical finding persists while live, and reverts its own fixes in reverse order after 5 minutes
// clean. "Clean" is "no warning or critical finding while live": info findings (many_browser_sources) never trigger a
// step and never hold a revert back; once the stream and recording stop, the 5 minutes run too. Turning it off reverts
// its own fixes at once. It never reverts a fix it did not apply.
class AutoMode {
public:
	static constexpr double kStepSeconds = 30.0;
	static constexpr double kCleanSeconds = 300.0;

	struct Action {
		enum class Kind { Apply, Revert } kind;
		FixId fix;
		bool operator==(const Action &o) const { return kind == o.kind && fix == o.fix; }
	};

	bool enabled() const { return enabled_; }
	void enable();
	// Off: every fix it applied, newest first, to revert now.
	std::vector<Action> disable();

	// Once per monitor sample. `possible(fix)`: the fix could be applied now (offered, not applied by anyone yet).
	// Returns the actions to run, in order: at most one Apply, or the Reverts of everything it applied.
	std::vector<Action> tick(double nowSeconds, bool live, const std::vector<Finding> &findings,
				 const std::function<bool(FixId)> &possible);

	// The fix is no longer applied by auto mode (the person undid it, it failed to apply, or what it changed went
	// away, e.g. the stream ended). A failed apply is not tried again until the findings clear.
	void forget(FixId fix, bool failed = false);

	const std::vector<FixId> &applied() const { return applied_; }

private:
	bool enabled_ = false;
	std::vector<FixId> applied_; // in the order applied
	std::vector<FixId> failed_;  // not tried again while the problem lasts
	std::optional<double> problemSince_, cleanSince_, lastStep_;
};

// ---- The dock's status line -------------------------------------------------------------------------------------------

enum class StatusLevel { Green, Amber, Red };
// No finding (or info only): green; any warning: amber; any critical: red.
StatusLevel statusLevel(const std::vector<Finding> &findings);
// Final review I2: the text follows the findings, not only the colour. "Frames are being lost" only when frames really
// are (a render_lag, encode_overload or network_drop warning or critical); otherwise a red or amber line says something
// needs attention or may hold the stream back (gpu_hot, vram_pressure, gpu_saturated alone lose no frames).
inline constexpr const char *kStatusLosingFrames = "Frames are being lost. See below.";
bool losingFrames(const std::vector<Finding> &findings);
const char *statusText(const std::vector<Finding> &findings);

// ---- performance_guard_latest (ruling R6) -----------------------------------------------------------------------------
//
// The proc handler `void performance_guard_latest(out string json)` on obs_get_proc_handler() returns this text:
//
//   {"facts": null | {"gpuVendor": "nvidia"|"amd"|"intel"|"other", "gpuName": string, "vramMB": number,
//                     "cpuCores": number, "cpuThreads": number, "ramMB": number,
//                     "encoders": [string, ...]},            // PcFacts field names; encoder ids as pc-facts.hpp
//    "findings": [{"id": string, "severity": "info"|"warning"|"critical", "text": string,
//                  "fixIds": [string, ...]}, ...]}          // the newest analyze() result (findings.hpp ids)
//
// facts is null until the guard has probed the PC (a few seconds after OBS finished loading); findings is [] until the
// first sample. Strings are valid UTF-8 JSON strings (invalid bytes become U+FFFD).
std::string latestJson(const std::optional<PcFacts> &facts, const std::vector<Finding> &findings);
// A JSON string literal, quotes included.
std::string jsonString(std::string_view s);

// performance_guard_recommend(out string json) (Task 4.1, the bridge's first-run wizard "Best settings for this PC"):
//   {"tier": 1-4, "encoder": string, "canvas": [w, h], "output": [w, h], "fps": number,
//    "downscaleFilter": "bicubic"|"lanczos", "bitrateKbps": number, "reasons": [string, ...]}
// (tiers.hpp Recommendation; encoder ids as pc-facts.hpp), or {"recommendation":null} until the PC has been probed.
std::string recommendationJson(const std::optional<Recommendation> &r);

} // namespace cf::guard
