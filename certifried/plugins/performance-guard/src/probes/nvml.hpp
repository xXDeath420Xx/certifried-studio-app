#pragma once

// NVIDIA GPU temperature through NVML (Task 3.2). nvml.dll is the NVIDIA driver's own copy, loaded at run time from
// System32 (where current drivers put it) or the driver's NVSMI folder, by full path, never through the normal DLL
// search; the app never ships it (owner decision Q5). No NVIDIA driver, no file, or any error: "not available".
// Temperature is the only thing read.

#include <cstdint>
#include <memory>
#include <optional>

namespace cf::guard {

// Thread-safe for one caller at a time (the stats probe holds its own lock). Loading and NVML's init happen in the
// constructor; the destructor shuts NVML down and unloads the DLL.
class Nvml {
public:
	Nvml();
	~Nvml();
	Nvml(const Nvml &) = delete;
	Nvml &operator=(const Nvml &) = delete;

	bool available() const;
	// Core temperature (degrees C) of the NVIDIA GPU whose PCI ids DXGI reported (DXGI_ADAPTER_DESC1 VendorId,
	// DeviceId, SubSysId). With several identical cards it cannot tell them apart and reports the hottest.
	std::optional<double> temperatureC(uint32_t vendorId, uint32_t deviceId, uint32_t subSysId);

	static constexpr unsigned kMaxDevices = 64;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace cf::guard
