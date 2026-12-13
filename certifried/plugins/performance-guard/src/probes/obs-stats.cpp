// Live stats (Task 3.2): OBS's frame counters (the calls the plan's "Facts" names: obs_get_lagged_frames,
// obs_get_total_frames, obs_get_average_frame_time_ns, video_output_get_skipped_frames, obs_output_get_frames_dropped,
// obs_output_get_congestion) plus the GPU probes, as one StatsSample.
//
// Two halves since Task 3.3 fix round 1 (I2): sampleObsCounters() reads libobs and runs on the Qt UI thread only.
// obs_get_video() dereferences the main canvas's mix, which obs_reset_video() frees and rebuilds; the frontend (Settings
// > Video, a profile switch, the guard's own lower_output_res / lower_fps) resets video on the UI thread, so reading
// there is serialised with every such reset, as OBS's own Stats dock does. sampleGpu() (PDH, NVML, DXGI) touches no
// libobs at all and runs on the monitor's worker.

#include "probes.hpp"

#include "nvml.hpp"
#include "obs-stats.hpp"
#include "pdh-gpu.hpp"

#include <obs.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>

namespace cf::guard {
namespace {

// The GPU side of a reading, set up on the first sampleGpu() and kept until shutdownProbes().
struct GpuProbes {
	ObsAdapter adapter;
	PdhGpu pdh;
	std::unique_ptr<Nvml> nvml; // only for an NVIDIA adapter
	std::unique_ptr<VideoMemoryReader> vram;
};

std::timed_mutex g_mutex;         // serialises readings and guards the two below
std::unique_ptr<GpuProbes> g_gpu; // under g_mutex
bool g_shutdown = false;          // under g_mutex: no new GPU probes after shutdownProbes()
constexpr std::chrono::seconds kLockWait{2};

bool serviceOutputProc(void *param, obs_output_t *output)
{
	auto *s = static_cast<StatsSample *>(param);
	if (!obs_output_active(output) || !(obs_output_get_flags(output) & OBS_OUTPUT_SERVICE)) {
		return true;
	}
	s->streaming = true;
	const int dropped = obs_output_get_frames_dropped(output);
	const int total = obs_output_get_total_frames(output);
	if (dropped > 0) {
		s->netDropped += static_cast<uint64_t>(dropped);
	}
	if (total > 0) {
		s->netTotal += static_cast<uint64_t>(total);
	}
	const float congestion = obs_output_get_congestion(output);
	if (congestion >= 0.0f && congestion <= 1.0f) {
		s->netCongestion = std::max(s->netCongestion.value_or(0.0), static_cast<double>(congestion));
	}
	return true;
}

bool browserSourceProc(void *param, obs_source_t *source)
{
	const char *id = obs_source_get_unversioned_id(source);
	if (id && std::strcmp(id, "browser_source") == 0 && obs_source_active(source)) {
		auto *n = static_cast<uint32_t *>(param);
		if (*n < UINT32_MAX) {
			++*n;
		}
	}
	return true;
}

void readObsCounters(StatsSample &s)
{
	s.renderLagged = obs_get_lagged_frames();
	s.renderTotal = obs_get_total_frames();
	if (video_t *video = obs_get_video()) {
		s.encodeSkipped = video_output_get_skipped_frames(video);
		s.encodeTotal = video_output_get_total_frames(video);
	}
	s.avgFrameTimeNs = obs_get_average_frame_time_ns();
	s.frameIntervalNs = obs_get_frame_interval_ns();
	obs_enum_outputs(&serviceOutputProc, &s);
	obs_enum_sources(&browserSourceProc, &s.browserSourcesActive);
}

void readGpu(GpuProbes &gpu, StatsSample &s)
{
	if (!gpu.adapter.info) {
		return;
	}
	const AdapterInfo &a = *gpu.adapter.info;
	s.gpuUtil = gpu.pdh.utilization(a.luid);
	if (gpu.nvml) {
		s.gpuTempC = gpu.nvml->temperatureC(a.vendorId, a.deviceId, a.subSysId);
	}
	if (gpu.vram) {
		if (const auto m = gpu.vram->read()) {
			s.vramUsedMB = m->usedMB;
			s.vramBudgetMB = m->budgetMB;
		}
	}
}

} // namespace

StatsSample sampleObsCounters()
{
	StatsSample s;
	if (probesClosed()) {
		return s;
	}
	try {
		readObsCounters(s);
	} catch (...) {
		s = StatsSample{};
	}
	return s;
}

void sampleGpu(const ObsAdapter &adapter, StatsSample &s)
{
	try {
		std::unique_lock<std::timed_mutex> lock(g_mutex, std::defer_lock);
		if (!lock.try_lock_for(kLockWait) || g_shutdown) {
			return;
		}
		// Set up once, from the adapter the caller found on the UI thread; retried while none was found.
		if (!g_gpu || (!g_gpu->adapter.info && adapter.info)) {
			auto gpu = std::make_unique<GpuProbes>();
			gpu->adapter = adapter;
			if (gpu->adapter.info) {
				const AdapterInfo &a = *gpu->adapter.info;
				if (vendorFromPciId(a.vendorId) == GpuVendor::Nvidia) {
					gpu->nvml = std::make_unique<Nvml>();
				}
				gpu->vram = std::make_unique<VideoMemoryReader>(a.luid);
			}
			g_gpu = std::move(gpu);
		}
		readGpu(*g_gpu, s);
	} catch (...) {
		s.gpuUtil.reset();
		s.gpuTempC.reset();
		s.vramUsedMB.reset();
		s.vramBudgetMB.reset();
	}
}

void shutdownStatsProbes()
{
	try {
		std::unique_lock<std::timed_mutex> lock(g_mutex, std::defer_lock);
		if (!lock.try_lock_for(kLockWait)) {
			// A reading is stuck in a driver: leave the probes to it (the process is exiting) rather than wait.
			return;
		}
		g_shutdown = true;
		g_gpu.reset();
	} catch (...) {
	}
}

} // namespace cf::guard
