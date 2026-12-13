#pragma once

// GPU utilisation from Windows' performance counters (Task 3.2): PDH "\GPU Engine(*)\Utilization Percentage", added by
// its English name (so it works on a German or Japanese Windows), summed per engine over all processes of one adapter
// (by LUID) and reported as the busiest engine (gpuUtilization() in probe-rules). Read-only, no OBS.

#include <memory>
#include <optional>

#include "probe-rules.hpp"

namespace cf::guard {

// Not thread-safe: one owner calls utilization(), about once a second. The counter is a rate, so the first call after
// construction only primes it and returns nullopt.
class PdhGpu {
public:
	PdhGpu();
	~PdhGpu();
	PdhGpu(const PdhGpu &) = delete;
	PdhGpu &operator=(const PdhGpu &) = delete;

	bool available() const;
	std::optional<double> utilization(const AdapterLuid &adapter);

	// The counter array PDH hands back is capped at this many bytes (a PC with many processes has thousands of
	// GPU Engine instances, about 100 bytes each); past it, the reading is "not available".
	static constexpr size_t kMaxBufferBytes = 16u * 1024u * 1024u;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace cf::guard
