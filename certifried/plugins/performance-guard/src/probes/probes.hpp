#pragma once

// The performance guard's read-only probes (Task 3.2), as plain functions for the live monitor (Task 3.3) to call on
// its timer. Every probe is read-only, never throws into OBS, and reports a value it could not read as "not available"
// (an empty name, 0, nullopt, or a WinCheck that says so).
//
// Threads: probeFacts(), sampleStats() and windowsChecks(path) may be called from any thread except OBS's graphics
// thread (they briefly take the graphics lock to learn which adapter OBS renders on, once). recordingPath() and the
// no-argument windowsChecks() read the profile and must be called on the Qt UI thread. shutdownProbes() at unload.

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

// One reading of OBS's counters and the GPU (utilisation by PDH, temperature by NVML on NVIDIA, this process's video
// memory by DXGI). Feed consecutive readings to toSample() for analyze(). The first call sets the GPU probes up (PDH
// needs two readings, so gpuUtil is nullopt on the first). Calls are serialised; a call that cannot get the lock within
// 2 s (an earlier one stuck in a driver) returns OBS's counters only.
StatsSample sampleStats();

// The recording folder from the current profile (Simple or Advanced output, standard or FFmpeg recording), UTF-8.
// Qt UI thread only. "" when there is none.
std::string recordingPath();

// The six Windows checks (hags, game_mode, game_dvr, power_plan, disk, driver) for a recording folder (UTF-8; "" makes
// the disk check "not available"). The disk read gives up after 2 s (a network drive that does not answer).
std::vector<WinCheck> windowsChecks(const std::string &recordingPathUtf8);
// The same for the current profile's recording folder. Qt UI thread only (it reads the profile); the disk read can
// take up to 2 s, so the monitor should prefer recordingPath() on the UI thread and the overload on its worker.
std::vector<WinCheck> windowsChecks();

// Releases the GPU probes (PDH query, NVML). Call at unload after the callers have stopped; if a reading is still stuck
// in a driver after 2 s it leaks them instead of waiting longer.
void shutdownProbes();

} // namespace cf::guard
