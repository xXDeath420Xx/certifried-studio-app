#include "monitor.hpp"

#include "fix-rules.hpp"
#include "pinned-thread.hpp"
#include "probes.hpp"

#include <obs-module.h>

#include <chrono>
#include <cstdio>

namespace cf::guard {

namespace {

using Clock = std::chrono::steady_clock;

double monoSeconds()
{
	return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

std::string optionalNumber(const std::optional<double> &v, const char *format)
{
	if (!v) {
		return "n/a";
	}
	char buf[32];
	std::snprintf(buf, sizeof(buf), format, *v);
	return buf;
}

std::string statsLine(const StatsSample &s)
{
	char counts[160];
	std::snprintf(counts, sizeof(counts), " lagged=%llu/%llu skipped=%llu/%llu browserSources=%u streaming=%s",
		      static_cast<unsigned long long>(s.renderLagged), static_cast<unsigned long long>(s.renderTotal),
		      static_cast<unsigned long long>(s.encodeSkipped), static_cast<unsigned long long>(s.encodeTotal),
		      s.browserSourcesActive, s.streaming ? "yes" : "no");
	return "[performance-guard] stats gpuUtil=" + optionalNumber(s.gpuUtil, "%.1f") +
	       " gpuTempC=" + optionalNumber(s.gpuTempC, "%.0f") + " vramMB=" + optionalNumber(s.vramUsedMB, "%.0f") +
	       "/" + optionalNumber(s.vramBudgetMB, "%.0f") + counts;
}

} // namespace

bool Monitor::start(const PcFacts &facts, const ObsAdapter &adapter, const std::string &recordingPath, Ready ready)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (started_ || stopping_) {
		return false;
	}
	started_ = true;
	facts_ = facts;
	adapter_ = adapter;
	recordingPath_ = recordingPath;
	ready_ = std::move(ready);
	latestJson_ = cf::guard::latestJson(std::nullopt, {});
	stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	fedEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (!stopEvent_ || !fedEvent_) {
		blog(LOG_WARNING, "[performance-guard] could not start the monitor (no event)");
		return false;
	}
	if (!startPinnedThread([this]() { run(); }, &thread_)) {
		blog(LOG_WARNING, "[performance-guard] could not start the monitor (no thread)");
		return false;
	}
	return true;
}

void Monitor::feed(const StatsSample &obsCounters)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (!started_ || stopping_ || !fedEvent_) {
		return;
	}
	fed_ = obsCounters;
	SetEvent(fedEvent_);
}

void Monitor::setRecordingPath(const std::string &path)
{
	std::lock_guard<std::mutex> lock(mutex_);
	recordingPath_ = path;
}

std::shared_ptr<const MonitorSnapshot> Monitor::take()
{
	std::lock_guard<std::mutex> lock(mutex_);
	auto out = std::move(pending_);
	pending_.reset();
	return out;
}

std::string Monitor::latestJson() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return latestJson_.empty() ? cf::guard::latestJson(std::nullopt, {}) : latestJson_;
}

void Monitor::requestStop()
{
	std::lock_guard<std::mutex> lock(mutex_);
	stopping_ = true;
	ready_ = nullptr;
	if (stopEvent_) {
		SetEvent(stopEvent_);
	}
}

bool Monitor::join(DWORD waitMs)
{
	requestStop();
	HANDLE thread = nullptr, stopEvent = nullptr;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		thread = thread_;
		stopEvent = stopEvent_;
		thread_ = nullptr;
	}
	bool finished = true;
	if (thread) {
		finished = WaitForSingleObject(thread, waitMs) == WAIT_OBJECT_0;
		CloseHandle(thread);
	}
	// A worker still inside a probe keeps using the events: then they are left to it (the process is ending).
	if (finished && stopEvent) {
		std::lock_guard<std::mutex> lock(mutex_);
		CloseHandle(stopEvent_);
		stopEvent_ = nullptr;
		if (fedEvent_) {
			CloseHandle(fedEvent_);
			fedEvent_ = nullptr;
		}
	}
	return finished;
}

bool Monitor::stopping() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return stopping_;
}

// Written under the mutex and only while not stopping: no line once unload has begun.
void Monitor::log(const std::string &line)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (!stopping_) {
		blog(LOG_INFO, "%s", line.c_str());
	}
}

void Monitor::publish(std::shared_ptr<MonitorSnapshot> snap)
{
	Ready ready;
	std::string json = cf::guard::latestJson(snap->facts, snap->findings);
	{
		std::lock_guard<std::mutex> lock(mutex_);
		latestJson_ = std::move(json);
		const bool wasWaiting = pending_ != nullptr;
		pending_ = std::move(snap);
		if (!wasWaiting && !stopping_) {
			ready = ready_;
		}
	}
	// Called without the lock: it only posts to the UI thread, whose handler checks that the plugin still runs.
	if (ready) {
		ready();
	}
}

// The worker. It never calls libobs (the UI thread reads OBS's counters and hands them over through feed()). Nothing
// here throws out of the thread: each step is wrapped, and startPinnedThread catches the rest.
void Monitor::run()
{
	PcFacts facts;
	ObsAdapter adapter;
	std::string path;
	HANDLE waits[2] = {};
	{
		std::lock_guard<std::mutex> lock(mutex_);
		facts = facts_;
		adapter = adapter_;
		path = recordingPath_;
		waits[0] = stopEvent_;
		waits[1] = fedEvent_;
	}
	if (stopping()) {
		return;
	}
	const Recommendation rec = recommend(facts);
	std::vector<WinCheck> checks = windowsChecks(path, adapter);
	log("[performance-guard] windows checks: " + formatChecksLine(checks));
	{
		auto snap = std::make_shared<MonitorSnapshot>();
		snap->monoSeconds = monoSeconds();
		snap->facts = facts;
		snap->recommendation = rec;
		snap->checks = checks;
		publish(std::move(snap));
	}

	std::optional<StatsSample> prev;
	StatsWindow window;
	TempHistory history;
	uint64_t seq = 0;
	bool warned = false;
	for (;;) {
		// Woken by a reading from the UI thread's timer, or by the stop event.
		if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0 + 1 || stopping()) {
			return;
		}
		std::optional<StatsSample> fed;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			fed.swap(fed_);
		}
		if (!fed) {
			continue;
		}
		try {
			StatsSample cur = *fed;
			sampleGpu(adapter, cur);
			if (!prev) { // the first reading only primes the deltas (and PDH's rate)
				prev = cur;
				continue;
			}
			const Sample s = toSample(&*prev, cur);
			prev = cur;
			const double t = monoSeconds();
			if (cur.gpuTempC) {
				history.add(t, *cur.gpuTempC);
			}
			window.push(s);
			auto snap = std::make_shared<MonitorSnapshot>();
			snap->findings = analyze(window, {facts.gpuVendor, &history});
			snap->seq = ++seq;
			snap->monoSeconds = t;
			snap->facts = facts;
			snap->recommendation = rec;
			snap->stats = cur;
			snap->perSecond = s;
			if (seq == 1) {
				log(statsLine(cur));
			}
			if (seq % kChecksEverySamples == 0 && !stopping()) {
				{
					std::lock_guard<std::mutex> lock(mutex_);
					path = recordingPath_;
				}
				checks = windowsChecks(path, adapter);
			}
			snap->checks = checks;
			publish(std::move(snap));
		} catch (...) {
			if (!warned) {
				warned = true;
				log("[performance-guard] a monitor sample failed; the monitor keeps going");
			}
		}
	}
}

} // namespace cf::guard
