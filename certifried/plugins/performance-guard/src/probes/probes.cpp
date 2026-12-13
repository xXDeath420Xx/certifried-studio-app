// The probes' public functions (probes.hpp, Task 3.2): which GPU OBS renders on, PC facts, the recording folder and the
// Windows checks. sampleObsCounters() and sampleGpu() are in obs-stats.cpp.

#include "probes.hpp"

#include "encoders.hpp"
#include "obs-stats.hpp"
#include "win-util.hpp"
#include "windows-checks.hpp"

#include <obs-frontend-api.h>
#include <obs.h>
#include <util/bmem.h>
#include <util/platform.h>

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <limits>
#include <mutex>

namespace cf::guard {
namespace {

using Microsoft::WRL::ComPtr;

std::atomic<bool> g_closed{false};
std::mutex g_adapterMutex;
std::optional<ObsAdapter> g_adapter; // under g_adapterMutex; set once a GPU was found

// obs_enter_graphics / obs_leave_graphics, released on every path.
struct GraphicsLock {
	GraphicsLock() { obs_enter_graphics(); }
	~GraphicsLock() { obs_leave_graphics(); }
	GraphicsLock(const GraphicsLock &) = delete;
	GraphicsLock &operator=(const GraphicsLock &) = delete;
};

// The LUID of the adapter OBS's D3D11 device was made on. Holds the graphics lock only for the few COM calls.
std::optional<AdapterLuid> deviceLuid()
{
	GraphicsLock lock;
	if (gs_get_device_type() != GS_DEVICE_DIRECT3D_11) {
		return std::nullopt;
	}
	auto *device = static_cast<ID3D11Device *>(gs_get_device_obj());
	if (!device) {
		return std::nullopt;
	}
	ComPtr<IDXGIDevice> dxgi;
	ComPtr<IDXGIAdapter> adapter;
	DXGI_ADAPTER_DESC desc{};
	if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) ||
	    FAILED(adapter->GetDesc(&desc))) {
		return std::nullopt;
	}
	return AdapterLuid{desc.AdapterLuid.HighPart, desc.AdapterLuid.LowPart};
}

uint32_t toMB(uint64_t bytes)
{
	const uint64_t mb = bytes / (1024ull * 1024ull);
	return mb > std::numeric_limits<uint32_t>::max() ? std::numeric_limits<uint32_t>::max()
							 : static_cast<uint32_t>(mb);
}

} // namespace

bool probesClosed()
{
	return g_closed.load();
}

ObsAdapter obsAdapter()
{
	try {
		{
			std::lock_guard<std::mutex> lock(g_adapterMutex);
			if (g_adapter) {
				return *g_adapter;
			}
		}
		if (probesClosed()) {
			return ObsAdapter{};
		}
		ObsAdapter a;
		if (const auto luid = deviceLuid()) {
			if ((a.info = adapterByLuid(*luid))) {
				a.source = "device";
			}
		}
		if (!a.info) {
			obs_video_info ovi{};
			if (obs_get_video_info(&ovi) && (a.info = adapterByIndex(ovi.adapter))) {
				a.source = "index";
			}
		}
		if (a.info) {
			std::lock_guard<std::mutex> lock(g_adapterMutex);
			g_adapter = a;
		}
		return a;
	} catch (...) {
		return ObsAdapter{};
	}
}

PcFacts probeFacts(FactsLogExtra *report)
{
	const auto t0 = std::chrono::steady_clock::now();
	PcFacts f;
	FactsLogExtra x;
	try {
		const ObsAdapter a = obsAdapter();
		x.adapterSource = a.source;
		if (a.info) {
			f.gpuName = a.info->name;
			f.gpuVendor = vendorFromPciId(a.info->vendorId);
			f.vramMB = toMB(a.info->dedicatedVideoBytes);
		}
		const int cores = os_get_physical_cores();
		const int threads = os_get_logical_cores();
		f.cpuCores = cores > 0 ? static_cast<uint32_t>(cores) : 0;
		f.cpuThreads = threads > 0 ? static_cast<uint32_t>(threads) : 0;
		f.ramMB = toMB(os_get_sys_total_size());

		if (probesClosed()) {
			return f;
		}
		const EncoderProbe e = probeEncoders();
		f.encoders = e.encoders;
		x.encodersTested = e.tested;
		x.encodersTestFailed = e.failed;
		x.encoderTestSkipped = e.skipped;
	} catch (...) {
	}
	x.probeMs = static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
	if (report) {
		*report = x;
	}
	return f;
}

std::string recordingPath()
{
	try {
		char *path = obs_frontend_get_current_record_output_path();
		if (!path) {
			return {};
		}
		std::string out(path, strnlen(path, 32767 * 3));
		bfree(path);
		return out;
	} catch (...) {
		return {};
	}
}

std::vector<WinCheck> windowsChecks(const std::string &recordingPathUtf8)
{
	return windowsChecks(recordingPathUtf8, obsAdapter());
}

std::vector<WinCheck> windowsChecks(const std::string &recordingPathUtf8, const ObsAdapter &a)
{
	try {
		std::optional<uint64_t> umd;
		GpuVendor vendor = GpuVendor::Other;
		if (a.info) {
			umd = a.info->umdVersion;
			vendor = vendorFromPciId(a.info->vendorId);
		}
		return systemChecks(widen(recordingPathUtf8), umd, vendor);
	} catch (...) {
		return {};
	}
}

std::vector<WinCheck> windowsChecks()
{
	return windowsChecks(recordingPath());
}

void shutdownProbes()
{
	g_closed.store(true);
	shutdownStatsProbes();
}

} // namespace cf::guard
