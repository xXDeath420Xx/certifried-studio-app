// CertiFried performance guard: module entry. Task 3.1 is the core library (src/core), Task 3.2 the read-only probes
// (src/probes/probes.hpp). Once OBS has finished loading, a worker reads the PC facts, the Windows checks and one stats
// sample and logs them (one "[performance-guard] facts ..." line); the probing never runs on OBS's UI thread and never
// while an output is active (encoders.hpp). Task 3.3 adds the monitor, the dock and the proc handler.

#include "pinned-thread.hpp"
#include "probe-rules.hpp"
#include "probes.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <windows.h>

#include <cstdio>
#include <mutex>
#include <string>

OBS_DECLARE_MODULE()

MODULE_EXPORT const char *obs_module_name(void)
{
	return "CertiFried Performance Guard";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Recommends stream settings for this PC and watches for performance problems.";
}

namespace {

using namespace cf::guard;

// The start-up probe's state. g_mutex guards all of it; a log line is written under it only while not stopping, so no
// line is written once unload has begun.
std::mutex g_mutex;
bool g_started = false;
bool g_stopping = false;
HANDLE g_stopEvent = nullptr; // manual reset; set at EXIT/unload
HANDLE g_startup = nullptr;   // the start-up worker
constexpr DWORD kUnloadWaitMs = 3000;

bool stopping()
{
	std::lock_guard<std::mutex> lock(g_mutex);
	return g_stopping;
}

void logIfRunning(const std::string &line)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (!g_stopping) {
		blog(LOG_INFO, "%s", line.c_str());
	}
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

// On the worker. Each step first checks that unload has not begun; nothing here throws (the probes catch everything,
// and startPinnedThread catches whatever is left).
void startupProbe(const std::string &recPath, HANDLE stopEvent)
{
	if (stopping()) {
		return;
	}
	FactsLogExtra extra;
	const PcFacts facts = probeFacts(&extra);
	logIfRunning(formatFactsLine(facts, extra));

	if (stopping()) {
		return;
	}
	logIfRunning("[performance-guard] windows checks: " + formatChecksLine(windowsChecks(recPath)));

	// Two readings a second apart: GPU utilisation is a rate.
	if (stopping()) {
		return;
	}
	sampleStats();
	if (WaitForSingleObject(stopEvent, 1000) != WAIT_TIMEOUT) {
		return;
	}
	logIfRunning(statsLine(sampleStats()));
}

void requestStop()
{
	std::lock_guard<std::mutex> lock(g_mutex);
	g_stopping = true;
	if (g_stopEvent) {
		SetEvent(g_stopEvent);
	}
}

void startStartupProbe()
{
	// The recording folder is read here, on the UI thread (the profile is not safe to read from the worker).
	const std::string recPath = recordingPath();
	std::lock_guard<std::mutex> lock(g_mutex);
	if (g_started || g_stopping) {
		return;
	}
	g_started = true;
	g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	if (!g_stopEvent) {
		blog(LOG_WARNING, "[performance-guard] could not start the PC probe (no event)");
		return;
	}
	HANDLE stopEvent = g_stopEvent;
	if (!startPinnedThread([recPath, stopEvent]() { startupProbe(recPath, stopEvent); }, &g_startup)) {
		blog(LOG_WARNING, "[performance-guard] could not start the PC probe (no thread)");
	}
}

void onFrontendEvent(enum obs_frontend_event event, void *)
{
	try {
		if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
			startStartupProbe();
		} else if (event == OBS_FRONTEND_EVENT_EXIT) {
			requestStop();
		}
	} catch (...) {
		blog(LOG_WARNING, "[performance-guard] handling a frontend event failed");
	}
}

} // namespace

bool obs_module_load(void)
{
	obs_frontend_add_event_callback(onFrontendEvent, nullptr);
	return true;
}

void obs_module_unload(void)
{
	try {
		obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
		requestStop();
		HANDLE worker = nullptr;
		HANDLE stopEvent = nullptr;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			worker = g_startup;
			stopEvent = g_stopEvent;
			g_startup = nullptr;
			g_stopEvent = nullptr;
		}
		bool finished = true;
		if (worker) {
			finished = WaitForSingleObject(worker, kUnloadWaitMs) == WAIT_OBJECT_0;
			CloseHandle(worker);
			if (!finished) {
				blog(LOG_WARNING,
				     "[performance-guard] the PC probe is still busy at exit; leaving it to finish");
			}
		}
		// A worker that is still running holds the module and still uses its stop event: then both are left to it.
		if (stopEvent && finished) {
			CloseHandle(stopEvent);
		}
		shutdownProbes();
	} catch (...) {
	}
}
