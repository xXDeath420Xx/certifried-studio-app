#pragma once

// Internal to the probes: obs-stats.cpp owns the GPU probes behind sampleStats(); probes.cpp's shutdownProbes() ends
// them through this.

namespace cf::guard {

void shutdownStatsProbes();

// True from shutdownProbes() on: the probes then touch OBS no more (a probe that was stuck in a driver call past the
// unload deadline must not call into a libobs that has shut down when it comes back).
bool probesClosed();

} // namespace cf::guard
