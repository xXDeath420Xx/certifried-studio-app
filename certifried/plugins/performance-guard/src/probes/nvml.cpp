#include "nvml.hpp"

#include "probe-rules.hpp"

#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>

#include <algorithm>
#include <string>

namespace cf::guard {
namespace {

// The few NVML declarations used (nvml.h, NVML API version 11+). Return code 0 is NVML_SUCCESS.
using nvmlReturn_t = int;
using nvmlDevice_t = struct nvmlDevice_st *;
constexpr nvmlReturn_t kNvmlSuccess = 0;
constexpr int kNvmlTemperatureGpu = 0; // NVML_TEMPERATURE_GPU

struct NvmlPciInfo { // nvmlPciInfo_t
	char busIdLegacy[16];
	unsigned int domain;
	unsigned int bus;
	unsigned int device;
	unsigned int pciDeviceId;    // device << 16 | vendor
	unsigned int pciSubSystemId; // subsystem << 16 | subsystem vendor
	char busId[32];
};

using InitFn = nvmlReturn_t (*)();
using ShutdownFn = nvmlReturn_t (*)();
using CountFn = nvmlReturn_t (*)(unsigned int *);
using HandleFn = nvmlReturn_t (*)(unsigned int, nvmlDevice_t *);
using PciFn = nvmlReturn_t (*)(nvmlDevice_t, NvmlPciInfo *);
using TempFn = nvmlReturn_t (*)(nvmlDevice_t, int, unsigned int *);

HMODULE loadNvml()
{
	// 1. System32 only (LOAD_LIBRARY_SEARCH_SYSTEM32): current NVIDIA drivers install nvml.dll there.
	if (HMODULE m = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
		return m;
	}
	// 2. Older drivers: <Program Files>\NVIDIA Corporation\NVSMI\nvml.dll, by full path; its own folder is searched
	// for what it needs, the app's folder and the current directory are not.
	PWSTR pf = nullptr;
	HMODULE m = nullptr;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, &pf)) && pf) {
		std::wstring path(pf);
		if (!path.empty() && path.size() < MAX_PATH) {
			path += L"\\NVIDIA Corporation\\NVSMI\\nvml.dll";
			if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
				m = LoadLibraryExW(path.c_str(), nullptr,
						   LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
			}
		}
	}
	if (pf) {
		CoTaskMemFree(pf);
	}
	return m;
}

} // namespace

struct Nvml::Impl {
	HMODULE dll = nullptr;
	bool initialized = false;
	ShutdownFn shutdown = nullptr;
	CountFn count = nullptr;
	HandleFn handle = nullptr;
	PciFn pci = nullptr;
	TempFn temp = nullptr;
};

Nvml::Nvml()
{
	try {
		impl_ = std::make_unique<Impl>();
		impl_->dll = loadNvml();
		if (!impl_->dll) {
			return;
		}
		auto sym = [this](const char *name) {
			return GetProcAddress(impl_->dll, name);
		};
		auto init = reinterpret_cast<InitFn>(sym("nvmlInit_v2"));
		impl_->shutdown = reinterpret_cast<ShutdownFn>(sym("nvmlShutdown"));
		impl_->count = reinterpret_cast<CountFn>(sym("nvmlDeviceGetCount_v2"));
		impl_->handle = reinterpret_cast<HandleFn>(sym("nvmlDeviceGetHandleByIndex_v2"));
		impl_->pci = reinterpret_cast<PciFn>(sym("nvmlDeviceGetPciInfo_v3"));
		if (!impl_->pci) {
			impl_->pci = reinterpret_cast<PciFn>(sym("nvmlDeviceGetPciInfo_v2")); // same struct
		}
		impl_->temp = reinterpret_cast<TempFn>(sym("nvmlDeviceGetTemperature"));
		if (!init || !impl_->shutdown || !impl_->count || !impl_->handle || !impl_->pci || !impl_->temp ||
		    init() != kNvmlSuccess) {
			FreeLibrary(impl_->dll);
			impl_->dll = nullptr;
			return;
		}
		impl_->initialized = true;
	} catch (...) {
	}
}

Nvml::~Nvml()
{
	if (!impl_ || !impl_->dll) {
		return;
	}
	if (impl_->initialized) {
		impl_->shutdown();
	}
	FreeLibrary(impl_->dll);
}

bool Nvml::available() const
{
	return impl_ && impl_->initialized;
}

std::optional<double> Nvml::temperatureC(uint32_t vendorId, uint32_t deviceId, uint32_t subSysId)
{
	try {
		if (!available()) {
			return std::nullopt;
		}
		unsigned int n = 0;
		if (impl_->count(&n) != kNvmlSuccess) {
			return std::nullopt;
		}
		n = std::min(n, kMaxDevices);
		std::optional<double> hottest;
		for (unsigned int i = 0; i < n; ++i) {
			nvmlDevice_t dev = nullptr;
			NvmlPciInfo pci{};
			if (impl_->handle(i, &dev) != kNvmlSuccess || !dev || impl_->pci(dev, &pci) != kNvmlSuccess) {
				continue;
			}
			if (!nvmlMatchesAdapter(pci.pciDeviceId, pci.pciSubSystemId, vendorId, deviceId, subSysId)) {
				continue;
			}
			unsigned int t = 0;
			if (impl_->temp(dev, kNvmlTemperatureGpu, &t) != kNvmlSuccess || t == 0 || t > 150) {
				continue;
			}
			hottest = std::max(hottest.value_or(0.0), static_cast<double>(t));
		}
		return hottest;
	} catch (...) {
		return std::nullopt;
	}
}

} // namespace cf::guard
