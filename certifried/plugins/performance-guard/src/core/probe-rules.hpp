#pragma once

// Pure rules behind the read-only probes (Task 3.2): the Windows checks' wording, ms-settings links and thresholds,
// free-space and driver-version math, GPU vendor and encoder classification, the PDH "GPU Engine" instance parser and
// per-adapter aggregation, the stats snapshot and its per-second deltas, and the facts log line. No OBS, no Qt, no
// Windows headers: every input is plain data the probes (src/probes) read, so the unit tests run anywhere.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "findings.hpp"
#include "pc-facts.hpp"

namespace cf::guard {

// ---- Windows checks (spec 10.9: advice only, nothing is ever changed) ------------------------------------------------

inline constexpr const char *kCheckHags = "hags";
inline constexpr const char *kCheckGameMode = "game_mode";
inline constexpr const char *kCheckGameDvr = "game_dvr";
inline constexpr const char *kCheckPowerPlan = "power_plan";
inline constexpr const char *kCheckDisk = "disk";
inline constexpr const char *kCheckDriver = "driver";

// A check the person can act on. ok=false means "worth a look"; a value that could not be read is ok=true with text
// saying so (advice only: never a false alarm). settingsUri is the Windows Settings page, "" when there is none.
struct WinCheck {
	std::string id;
	bool ok = true;
	std::string text;
	std::string settingsUri;
};

// The ms-settings: page for a check id ("" for the driver check and unknown ids).
const char *settingsUriFor(std::string_view checkId);

// HKLM\SYSTEM\CurrentControlSet\Control\GraphicsDrivers\HwSchMode: 2 on, 1 off; nullopt = value absent/unreadable.
WinCheck hagsCheck(std::optional<uint32_t> hwSchMode);
// HKCU\Software\Microsoft\GameBar\AutoGameModeEnabled: 0 off, anything else on; absent = Windows' default (on).
WinCheck gameModeCheck(std::optional<uint32_t> autoGameModeEnabled);
// Xbox Game Bar (ruling R36). The verdict comes only from background recording,
// HKCU\Software\Microsoft\Windows\CurrentVersion\GameDVR\HistoricalCaptureEnabled: exactly 1 is "attention" (it records
// the last minutes all the time, which costs GPU and encoder time while streaming); 0, any other value, absent or not a
// DWORD (nullopt) is ok. HKCU\System\GameConfigStore\GameDVR_Enabled (captures allowed at all; 1 on most PCs) is only
// reported in the text.
WinCheck gameDvrCheck(std::optional<uint32_t> gameDvrEnabled, std::optional<uint32_t> historicalCaptureEnabled);

// A registry value as RegGetValueW returned it (type, data, size in bytes) read as a REG_DWORD: nullopt unless the
// type is REG_DWORD (4) and the size is exactly 4 bytes. REG_DWORD_BIG_ENDIAN, REG_QWORD, strings: nullopt.
inline constexpr uint32_t kRegDword = 4;
std::optional<uint32_t> registryDword(uint32_t type, const void *data, size_t size);

// The active power scheme (PowerGetActiveScheme) as a lower-case GUID string without braces, and its friendly name
// (may be empty). Power saver is the one plan that is not ok.
inline constexpr const char *kPowerSaverGuid = "a1841308-3541-4fab-bc81-f71556f20b4a";
inline constexpr const char *kBalancedGuid = "381b4222-f694-41f0-9685-ff5bb260df2e";
inline constexpr const char *kHighPerformanceGuid = "8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c";
inline constexpr const char *kUltimateGuid = "e9a42b02-d5df-448d-aa00-03f14749eb61";
WinCheck powerPlanCheck(std::optional<std::string> guidLower, std::string_view friendlyName);

// Free space on the recording drive. Below kDiskMinFreeBytes is not ok (OBS's own stats dock warns below 5 GB; we
// warn earlier so a long recording does not run out).
inline constexpr uint64_t kGiB = 1024ull * 1024ull * 1024ull;
inline constexpr uint64_t kDiskMinFreeBytes = 10 * kGiB;
struct DiskSpace {
	uint64_t freeBytes = 0;  // available to this user
	uint64_t totalBytes = 0; // size of the volume as this user sees it
};
// Percent free (0..100) with one decimal's worth of precision kept; nullopt when total is 0 or free > total.
std::optional<double> freePercent(uint64_t freeBytes, uint64_t totalBytes);
// volumeLabel is what the text names (e.g. "D:\"); reason explains a missing reading ("" = could not be read).
WinCheck diskCheck(std::optional<DiskSpace> space, std::string_view volumeLabel, std::string_view reason = {});

// The UMD driver version from DXGI's IDXGIAdapter::CheckInterfaceSupport (a LARGE_INTEGER's QuadPart): four 16-bit
// fields, most significant first, "aa.bb.ccccc.ddddd" as OBS logs it.
std::string formatDriverVersion(uint64_t umdQuadPart);
// NVIDIA's own numbering: the last five digits of ccccc*10000+ddddd as "xxx.yy" (32.0.15.6094 -> "560.94").
std::string nvidiaDriverVersion(uint64_t umdQuadPart);
// Information only (ok=true): the version, in NVIDIA's numbering too for an NVIDIA GPU.
WinCheck driverCheck(std::optional<uint64_t> umdQuadPart, GpuVendor vendor);

// The volume a path lives on, from the text alone (no file system access): "C:\" for a drive path, "\\server\share\"
// for a UNC path (also in the \\?\ and \\?\UNC\ forms). Empty for anything else: relative paths, device paths
// (\\.\...), \\?\GLOBALROOT and \\?\Volume{...} forms, embedded NULs, alternate data streams, overlong input.
std::wstring volumeRootOf(std::wstring_view path);

// One line for the log: "hags ok, game_mode ok, ..." with "attention" for ok=false.
std::string formatChecksLine(const std::vector<WinCheck> &checks);

// ---- GPU and encoders ------------------------------------------------------------------------------------------------

// PCI vendor id from DXGI_ADAPTER_DESC::VendorId. WARP (0x1414) and anything unknown is Other.
GpuVendor vendorFromPciId(uint32_t pciVendorId);

// An OBS encoder type, by its registered id and codec (obs_get_encoder_codec), mapped to the guard's encoder set:
// "nvenc" in the id is NVENC, "amf" AMF, "qsv" Quick Sync, "obs_x264" x264; codec "h264", "hevc" or "av1". Anything
// else (software AV1/HEVC encoders, FFmpeg VAAPI, unknown plugins) is nullopt. The caller skips deprecated and
// internal types (obs_get_encoder_caps) before asking.
std::optional<Encoder> classifyEncoder(std::string_view encoderId, std::string_view codec);

// NVML's PCI info (nvmlPciInfo_t: pciDeviceId = device << 16 | vendor, pciSubSystemId) against DXGI's adapter desc.
bool nvmlMatchesAdapter(uint32_t nvmlPciDeviceId, uint32_t nvmlPciSubSystemId, uint32_t dxgiVendorId,
			uint32_t dxgiDeviceId, uint32_t dxgiSubSysId);

// A DXGI adapter LUID (LUID::HighPart, LUID::LowPart).
struct AdapterLuid {
	int32_t high = 0;
	uint32_t low = 0;
	bool operator==(const AdapterLuid &o) const { return high == o.high && low == o.low; }
};

// A PDH "\GPU Engine(*)\Utilization Percentage" instance name, for example
// "pid_1234_luid_0x00000000_0x0000C0A3_phys_0_eng_3_engtype_VideoEncode". nullopt when it does not have that shape.
struct GpuEngineInstance {
	uint32_t pid = 0;
	AdapterLuid luid;
	uint32_t phys = 0;
	uint32_t eng = 0;
	std::string engType;
};
std::optional<GpuEngineInstance> parseGpuEngineInstance(std::wstring_view name);

// GPU utilisation of one adapter from PDH's per-process engine values: each engine's values are summed over all
// processes (the "per adapter LUID" sum), and the busiest engine is the adapter's utilisation, capped at 100, the way
// Task Manager shows it. Values that are not finite or are negative are ignored. nullopt when no instance belongs to
// the adapter.
std::optional<double> gpuUtilization(const std::vector<std::pair<std::wstring, double>> &instances,
				     const AdapterLuid &adapter);

// ---- Live stats ------------------------------------------------------------------------------------------------------

// One reading of OBS's counters and the GPU probes (sampleObsCounters() + sampleGpu()). Counters are running totals as OBS keeps them; the
// GPU values are nullopt when the probe has no reading.
struct StatsSample {
	uint64_t renderLagged = 0, renderTotal = 0;  // obs_get_lagged_frames, obs_get_total_frames
	uint64_t encodeSkipped = 0, encodeTotal = 0; // video_output_get_skipped_frames / _total_frames
	uint64_t netDropped = 0, netTotal = 0;       // summed over the active service (streaming) outputs
	bool streaming = false;                      // a service output is active
	std::optional<double> netCongestion;         // highest obs_output_get_congestion, 0..1, while streaming
	uint64_t avgFrameTimeNs = 0, frameIntervalNs = 0;
	std::optional<double> gpuUtil, gpuTempC;
	std::optional<double> vramUsedMB, vramBudgetMB; // this process's local video memory use and budget
	uint32_t browserSourcesActive = 0;
};

// The per-second Sample analyze() wants: counter deltas since prev (a counter that went down, because an output
// restarted, counts from zero again), and the gauges of cur. Without prev, every delta is 0.
Sample toSample(const StatsSample *prev, const StatsSample &cur);

// ---- Facts line ------------------------------------------------------------------------------------------------------

// Printable ASCII only (anything else becomes '?', and '"' and '\' become '\''), at most maxLen characters.
std::string cleanText(std::string_view s, size_t maxLen);

struct FactsLogExtra {
	uint32_t encodersTested = 0;     // hardware encoders test-created
	uint32_t encodersTestFailed = 0; // of those, how many failed to create
	bool encoderTestSkipped = false; // an output was active, so no test-create was done
	uint64_t probeMs = 0;
	std::string adapterSource; // "device" (OBS's D3D11 device), "index" (obs_video_info.adapter) or "none"
};
// "[performance-guard] facts gpu="<name>" vendor=<id> vramMB=<n> cpuCores=<n> cpuThreads=<n> ramMB=<n>
//  encoders=<id,...> tested=<ok>/<n> adapter=<src> probe_ms=<n>" on one line.
std::string formatFactsLine(const PcFacts &facts, const FactsLogExtra &extra);

} // namespace cf::guard
