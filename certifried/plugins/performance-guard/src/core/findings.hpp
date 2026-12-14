#pragma once

// Findings from live stats (Task 3.1). Pure: a StatsWindow (10 s of 1 Hz samples) in, Finding[] out. Task 3.2 fills
// Sample from OBS's counters and the GPU probes; Task 3.3 calls analyze() once a second and publishes the result
// (dock, performance_guard_latest). Nothing here reads a clock or touches OBS.
//
// Rules: a finding fires when its condition holds for at least 5 of the last 10 samples. A condition that cannot be
// evaluated for a sample (zero denominator, value missing or not a finite number) counts as "not met" for that
// sample. Counters are per-sample deltas (frames in that second), not running totals.

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "pc-facts.hpp"

namespace cf::guard {

inline constexpr size_t kWindowSamples = 10; // StatsWindow keeps this many; analyze() looks at no more
inline constexpr size_t kMinHits = 5;        // samples (of kWindowSamples) in which a condition must hold

struct Sample {
	uint64_t renderLagged = 0, renderTotal = 0;
	uint64_t encodeSkipped = 0, encodeTotal = 0;
	uint64_t netDropped = 0, netTotal = 0;
	uint64_t avgFrameTimeNs = 0;  // carried for the monitor and the dock; no finding reads it
	uint64_t frameIntervalNs = 0; // ditto
	std::optional<double> gpuUtil;   // percent 0..100; nullopt when the probe has no reading
	std::optional<double> gpuTempC;  // degrees C; nullopt when unavailable
	double vramUsedMB = 0, vramBudgetMB = 0; // budget 0 = unknown
	uint32_t browserSourcesActive = 0;
};

class StatsWindow {
public:
	// Oldest sample is dropped past kWindowSamples, so memory is bounded however often the caller pushes.
	void push(const Sample &s)
	{
		samples_.push_back(s);
		while (samples_.size() > kWindowSamples)
			samples_.pop_front();
	}
	void clear() { samples_.clear(); }
	const std::deque<Sample> &samples() const { return samples_; }

private:
	std::deque<Sample> samples_;
};

// GPU temperature over the last 10 minutes, for the "rises 8 C" rule of gpu_hot, which the 10 s window cannot see.
// The caller feeds it once per sample with a monotonic time in seconds (any origin). Bounded: entries older than
// 10 minutes are dropped and at most kMaxEntries are kept (a caller faster than 1 Hz loses the oldest first).
class TempHistory {
public:
	static constexpr double kSpanSeconds = 600.0;
	static constexpr size_t kMaxEntries = 1200;

	// Ignored: a time that is not finite or goes backwards, a temperature outside (0, 150] C or not finite.
	void add(double tSeconds, double tempC);
	void clear() { entries_.clear(); }
	size_t size() const { return entries_.size(); }
	std::optional<double> newest() const;
	std::optional<double> minimum() const; // lowest temperature kept (the last 10 minutes)
	// The newest reading taken at least `seconds` before the newest one; nullopt when the history is not that long.
	std::optional<double> before(double seconds) const;

private:
	struct Entry {
		double t, temp;
	};
	std::deque<Entry> entries_;
};

enum class Severity { Info, Warning, Critical };

inline const char *severityId(Severity s)
{
	switch (s) {
	case Severity::Info:
		return "info";
	case Severity::Warning:
		return "warning";
	case Severity::Critical:
		return "critical";
	}
	return "info";
}

// Finding ids.
inline constexpr const char *kFindRenderLag = "render_lag";
inline constexpr const char *kFindEncodeOverload = "encode_overload";
inline constexpr const char *kFindNetworkDrop = "network_drop";
inline constexpr const char *kFindGpuSaturated = "gpu_saturated";
inline constexpr const char *kFindVramPressure = "vram_pressure";
inline constexpr const char *kFindGpuHot = "gpu_hot";
inline constexpr const char *kFindManyBrowserSources = "many_browser_sources";

// Fix ids a finding points at. They are the ids of the guard's fixes (Task 3.3, fix-rules.hpp FixId), so the dock and
// performance_guard_latest share one vocabulary; kFixCoolGpu and kFixCheckNetwork are advice only (no fix button).
inline constexpr const char *kFixLowerOutputResolution = "lower_output_res";
inline constexpr const char *kFixLowerFps = "lower_fps";
inline constexpr const char *kFixHardwareEncoder = "switch_encoder";
inline constexpr const char *kFixLowerBitrate = "lower_bitrate_10";
inline constexpr const char *kFixCloseBrowserSources = "browser_fps_cap";
inline constexpr const char *kFixLighterScenes = "hide_optional_sources";
inline constexpr const char *kFixCoolGpu = "cool_gpu";
inline constexpr const char *kFixCheckNetwork = "check_network";

struct Finding {
	std::string id;
	Severity severity = Severity::Info;
	std::string text; // plain sentence for the person
	std::vector<std::string> fixIds;
};

struct AnalyzeContext {
	GpuVendor gpuVendor = GpuVendor::Other;  // gpu_hot's absolute limit: 83 C NVIDIA, 90 C everything else
	const TempHistory *tempHistory = nullptr; // optional; without it the rise rule is not evaluated
};

inline constexpr double kHotNvidiaC = 83.0;
inline constexpr double kHotOtherC = 90.0;
inline constexpr double kHotRiseC = 8.0;
// Final review I2: the rise rule counts only near the limit (the newest reading at most kHotRiseNearC below it) and
// while the temperature is still climbing (above the reading kHotClimbSeconds earlier), so a GPU warming from idle to a
// normal game load is no finding. A rise alone is a Warning; Critical stays for the absolute limit.
inline constexpr double kHotRiseNearC = 10.0;
inline constexpr double kHotClimbSeconds = 60.0;

// Findings in a fixed order: render_lag, encode_overload, network_drop, gpu_saturated, vram_pressure, gpu_hot,
// many_browser_sources. Only the newest kWindowSamples samples count; a shorter window works the same way (a finding
// still needs kMinHits samples).
std::vector<Finding> analyze(const StatsWindow &window, const AnalyzeContext &ctx = {});

} // namespace cf::guard
