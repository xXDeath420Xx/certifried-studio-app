#pragma once

// The performance guard's read-only probes (Task 3.2), as plain functions for the live monitor (Task 3.3) to call on
// its timer. Every probe is read-only, never throws into OBS, and reports a value it could not read as "not available"
// (an empty name, 0, nullopt, or a WinCheck that says so).
//
// Threads (since Task 3.3 fix round 1): everything that calls libobs runs on the Qt UI thread, where the frontend
// also resets video (obs_reset_video frees the canvas mix that obs_get_video() reads): obsAdapter(), probeFacts(),
// sampleObsCounters(), recordingPath() and the no-argument windowsChecks(). sampleGpu() and windowsChecks(path,
// adapter) touch no libobs and are for a worker thread (they can block on a driver or a drive for up to 2 s).
// shutdownProbes() at unload.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "dxgi-probe.hpp"
#include "pc-facts.hpp"
#include "probe-rules.hpp"

namespace cf::guard {

// The GPU OBS renders on: from OBS's own D3D11 device (source "device"), else the adapter index in obs_video_info
// (source "index", e.g. with the OpenGL renderer), else none. Cached after the first successful read.
struct ObsAdapter {
	std::optional<AdapterInfo> info;
	std::string source = "none";
};
ObsAdapter obsAdapter();

// Facts for recommend(): the GPU OBS renders on (name, vendor, dedicated VRAM), CPU cores and threads, RAM, and the
// encoders (encoders.hpp: test-created unless an output is active). report, when given, gets the log details.
PcFacts probeFacts(FactsLogExtra *report = nullptr);

// OBS's counters (running totals; GPU fields empty). Qt UI thread only. Feed consecutive readings, completed by
// sampleGpu(), to toSample() for analyze().
StatsSample sampleObsCounters();

// Adds the GPU readings to s: utilisation by PDH, temperature by NVML on NVIDIA, this process's video memory by DXGI,
// for the adapter obsAdapter() found (on the UI thread). No libobs. The first call sets the GPU probes up (PDH needs two
// readings, so gpuUtil is nullopt on the first). Calls are serialised; one that cannot get the lock within 2 s (an
// earlier one stuck in a driver) leaves the GPU fields empty.
void sampleGpu(const ObsAdapter &adapter, StatsSample &s);

// The recording folder from the current profile (Simple or Advanced output, standard or FFmpeg recording), UTF-8.
// Qt UI thread only. "" when there is none.
std::string recordingPath();

// The six Windows checks (hags, game_mode, game_dvr, power_plan, disk, driver) for a recording folder (UTF-8; "" makes
// the disk check "not available"). The disk read gives up after 2 s (a network drive that does not answer). This form
// asks obsAdapter() (libobs): UI thread.
std::vector<WinCheck> windowsChecks(const std::string &recordingPathUtf8);
// The same with the adapter already known (driver check): no libobs, for a worker thread.
std::vector<WinCheck> windowsChecks(const std::string &recordingPathUtf8, const ObsAdapter &adapter);
// The same for the current profile's recording folder. Qt UI thread only (it reads the profile); the disk read can
// take up to 2 s, so the monitor should prefer recordingPath() on the UI thread and the overload on its worker.
std::vector<WinCheck> windowsChecks();

// Releases the GPU probes (PDH query, NVML). Call at unload after the callers have stopped; if a reading is still stuck
// in a driver after 2 s it leaks them instead of waiting longer.
void shutdownProbes();

} // namespace cf::guard
