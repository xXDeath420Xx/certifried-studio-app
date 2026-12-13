#pragma once

// DXGI reads (Task 3.2): the GPU adapters with their names, PCI ids, VRAM and UMD driver version, and this process's
// local video memory use and budget (IDXGIAdapter3::QueryVideoMemoryInfo). Read-only, no OBS. Every function catches
// everything and reports "not available" (empty / nullopt).

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "probe-rules.hpp"

namespace cf::guard {

struct AdapterInfo {
	AdapterLuid luid;
	uint32_t index = 0; // position in IDXGIFactory1::EnumAdapters1 (what obs_video_info::adapter counts)
	std::string name;   // UTF-8, from DXGI_ADAPTER_DESC1::Description
	uint32_t vendorId = 0, deviceId = 0, subSysId = 0;
	uint64_t dedicatedVideoBytes = 0, sharedSystemBytes = 0;
	bool software = false;              // DXGI_ADAPTER_FLAG_SOFTWARE (WARP)
	std::optional<uint64_t> umdVersion; // CheckInterfaceSupport(IDXGIDevice) as a LARGE_INTEGER's QuadPart
};

// At most kMaxAdapters adapters, in EnumAdapters1 order.
inline constexpr size_t kMaxAdapters = 16;
std::vector<AdapterInfo> listAdapters();
std::optional<AdapterInfo> adapterByIndex(uint32_t index);
std::optional<AdapterInfo> adapterByLuid(const AdapterLuid &luid);

struct VideoMemory {
	double usedMB = 0;   // this process's current local (dedicated) video memory use
	double budgetMB = 0; // what the OS lets this process use before it starts paging
};

// Holds the adapter between reads so a 1 Hz caller does not create a DXGI factory every second. Not thread-safe: one
// owner (the stats probe) calls read().
class VideoMemoryReader {
public:
	explicit VideoMemoryReader(const AdapterLuid &luid);
	~VideoMemoryReader();
	VideoMemoryReader(const VideoMemoryReader &) = delete;
	VideoMemoryReader &operator=(const VideoMemoryReader &) = delete;
	std::optional<VideoMemory> read();

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace cf::guard
