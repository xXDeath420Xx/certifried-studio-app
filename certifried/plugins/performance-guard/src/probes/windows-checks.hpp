#pragma once

// The Windows checks' readers (Task 3.2, spec 10.9): read-only registry values, the active power plan, free space on
// the recording drive, and the GPU driver version. Nothing is ever written. No OBS: the recording path comes in as a
// parameter (probes.hpp reads it from the profile).

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "probe-rules.hpp"

namespace cf::guard {

// Reads a REG_DWORD from the 64-bit view. nullopt when the value is absent, of another type, or cannot be read.
std::optional<uint32_t> readRegistryDword(bool localMachine, const wchar_t *subKey, const wchar_t *valueName);

// The active power scheme as a lower-case GUID string and its friendly name (may be empty).
std::optional<std::string> activePowerScheme(std::string *friendlyName);

// Free space on the drive a path lives on. The Windows calls run on their own worker thread (pinned-thread.hpp) and are
// abandoned after the timeout, so a network drive that does not answer cannot hang the caller; while an abandoned call
// is still running, the next query does not start another one and reports "not available" at once.
struct DiskQuery {
	std::optional<DiskSpace> space;
	std::string volume; // what the text names: "D:\", "\\nas\share\" (UTF-8), "" when the path has no volume
	std::string reason; // why space is missing ("" when it is there)
};
// The call that does the blocking work (the path as configured and its volumeRootOf() root); tests pass a fake. Returns
// false when the drive cannot be read.
using FreeSpaceFn = bool (*)(const std::wstring &path, const std::wstring &volumeRoot, DiskSpace &out);
inline constexpr std::chrono::milliseconds kDiskTimeout{2000};
DiskQuery queryDiskSpace(const std::wstring &path, std::chrono::milliseconds timeout = kDiskTimeout,
			 FreeSpaceFn fn = nullptr);

// All six checks in a fixed order: hags, game_mode, game_dvr, power_plan, disk, driver. recordingPath may be empty
// (then the disk check is "not available"); umdVersion and vendor come from the GPU OBS renders on.
std::vector<WinCheck> systemChecks(const std::wstring &recordingPath, std::optional<uint64_t> umdVersion,
				   GpuVendor vendor);

} // namespace cf::guard
