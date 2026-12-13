#pragma once

// The live monitor (Task 3.3). Everything that reads libobs runs on the Qt UI thread (fix round 1, I2): the frontend
// resets video there (Settings > Video, a profile switch, the guard's own lower_output_res / lower_fps), and
// obs_reset_video() frees the canvas mix that obs_get_video() reads, so a reading on another thread could race it.
//
//   UI thread   once at FINISHED_LOADING: obsAdapter() and probeFacts() (plugin-main.cpp logs the facts line), then
//               start(); once a second a timer passes sampleObsCounters() to feed().
//   worker      the Windows checks (registry, power plan, free space: up to 2 s), the GPU probes for each fed reading
//               (sampleGpu(): PDH, NVML, DXGI, no libobs), toSample() per-second deltas, the 10 s window, the
//               10-minute temperature history and analyze(); each result goes back to the UI thread.
//
// Hand-over both ways keeps only the newest item: feed() overwrites a reading the worker has not taken yet, and the
// worker keeps one snapshot and calls `ready` only when none was waiting, so a busy thread never builds a queue.
// latestJson() (performance_guard_latest) may be called from any thread.

#include "findings.hpp"
#include "probe-rules.hpp"
#include "probes.hpp"
#include "tiers.hpp"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace cf::guard {

struct MonitorSnapshot {
	uint64_t seq = 0;       // samples analysed so far (0 = facts only, no sample yet)
	double monoSeconds = 0; // steady clock, seconds
	std::optional<PcFacts> facts;
	std::optional<Recommendation> recommendation;
	std::vector<Finding> findings;
	StatsSample stats; // the newest reading (running totals and gauges)
	Sample perSecond;  // its per-second deltas
	std::vector<WinCheck> checks;
};

class Monitor {
public:
	using Ready = std::function<void()>;

	// UI thread, once (FINISHED_LOADING), with the facts and adapter probed there. False when the thread could not
	// start.
	bool start(const PcFacts &facts, const ObsAdapter &adapter, const std::string &recordingPath, Ready ready);
	// UI thread, about once a second: OBS's counters for the next sample (sampleObsCounters()).
	void feed(const StatsSample &obsCounters);
	// UI thread: the recording folder for the next Windows checks.
	void setRecordingPath(const std::string &path);
	// UI thread: the newest snapshot not yet taken, or null.
	std::shared_ptr<const MonitorSnapshot> take();
	// Any thread: the performance_guard_latest JSON (fix-rules.hpp latestJson()).
	std::string latestJson() const;
	// Any thread: stop sampling (EXIT). `ready` may still run once for a snapshot published just before; the UI side
	// drops it (plugin-main.cpp g_uiAlive).
	void requestStop();
	// At unload: waits up to waitMs for the worker; a worker stuck in a driver call is left to finish (the module stays
	// loaded, see plugin-main.cpp). True when it ended.
	bool join(DWORD waitMs);

	static constexpr int kSampleMs = 1000; // the UI timer's interval
	static constexpr uint64_t kChecksEverySamples = 30;

private:
	void run();
	bool stopping() const;
	void log(const std::string &line);
	void publish(std::shared_ptr<MonitorSnapshot> snap);

	mutable std::mutex mutex_; // guards everything below
	bool started_ = false;
	bool stopping_ = false;
	HANDLE stopEvent_ = nullptr; // manual reset
	HANDLE fedEvent_ = nullptr;  // auto reset: a reading waits in fed_
	HANDLE thread_ = nullptr;
	PcFacts facts_;
	ObsAdapter adapter_;
	std::string recordingPath_;
	std::optional<StatsSample> fed_; // newest reading not yet taken by the worker
	Ready ready_;
	std::shared_ptr<const MonitorSnapshot> pending_; // newest, not yet taken
	std::string latestJson_;
};

} // namespace cf::guard
