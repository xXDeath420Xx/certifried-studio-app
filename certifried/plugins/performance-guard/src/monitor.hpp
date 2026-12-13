#pragma once

// The live monitor (Task 3.3). One worker thread: once OBS has finished loading it probes the PC facts and the Windows
// checks (logging the "[performance-guard] facts ..." line Task 3.2's smoke check expects), then samples OBS's counters
// and the GPU once per second (sampleStats() running totals -> toSample() per-second deltas), keeps the 10 s window
// and the 10-minute temperature history, runs analyze(), and hands each result to the UI thread. The Windows checks are
// read again every 30 s with the recording folder the UI thread passes in (recordingPath() is UI-thread only).
//
// Hand-over: the worker keeps only the newest snapshot and calls `ready` when there was none waiting, so a busy UI
// thread never builds a queue; the UI thread calls take(). latestJson() (performance_guard_latest) may be called from
// any thread.

#include "findings.hpp"
#include "probe-rules.hpp"
#include "tiers.hpp"

#include <windows.h>

#include <atomic>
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

	// UI thread, once (FINISHED_LOADING). False when the thread could not start.
	bool start(const std::string &recordingPath, Ready ready);
	// UI thread: the recording folder for the next Windows checks.
	void setRecordingPath(const std::string &path);
	// UI thread: the newest snapshot not yet taken, or null.
	std::shared_ptr<const MonitorSnapshot> take();
	// Any thread: the performance_guard_latest JSON (fix-rules.hpp latestJson()).
	std::string latestJson() const;
	// Any thread: stop sampling (EXIT). No call to `ready` starts after this returns.
	void requestStop();
	// At unload: waits up to waitMs for the worker; a worker stuck in a driver call is left to finish (the module stays
	// loaded, see plugin-main.cpp). True when it ended.
	bool join(DWORD waitMs);

	static constexpr DWORD kSampleMs = 1000;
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
	HANDLE thread_ = nullptr;
	std::string recordingPath_;
	Ready ready_;
	std::shared_ptr<const MonitorSnapshot> pending_; // newest, not yet taken
	std::string latestJson_;
};

} // namespace cf::guard
