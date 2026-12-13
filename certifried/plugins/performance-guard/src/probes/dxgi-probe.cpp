#include "dxgi-probe.hpp"

#include "win-util.hpp"

#include <dxgi1_4.h>
#include <wrl/client.h>

namespace cf::guard {
namespace {

using Microsoft::WRL::ComPtr;

AdapterInfo describe(IDXGIAdapter1 *adapter, uint32_t index)
{
	AdapterInfo info;
	info.index = index;
	DXGI_ADAPTER_DESC1 desc{};
	if (SUCCEEDED(adapter->GetDesc1(&desc))) {
		desc.Description[127] = L'\0';
		info.name = narrow(desc.Description, 128);
		info.vendorId = desc.VendorId;
		info.deviceId = desc.DeviceId;
		info.subSysId = desc.SubSysId;
		info.dedicatedVideoBytes = desc.DedicatedVideoMemory;
		info.sharedSystemBytes = desc.SharedSystemMemory;
		info.software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
		info.luid.high = desc.AdapterLuid.HighPart;
		info.luid.low = desc.AdapterLuid.LowPart;
	}
	LARGE_INTEGER umd{};
	if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd))) {
		info.umdVersion = static_cast<uint64_t>(umd.QuadPart);
	}
	return info;
}

ComPtr<IDXGIFactory1> factory()
{
	ComPtr<IDXGIFactory1> f;
	if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&f)))) {
		return nullptr;
	}
	return f;
}

} // namespace

std::vector<AdapterInfo> listAdapters()
{
	std::vector<AdapterInfo> out;
	try {
		ComPtr<IDXGIFactory1> f = factory();
		if (!f) {
			return out;
		}
		for (UINT i = 0; i < kMaxAdapters; ++i) {
			ComPtr<IDXGIAdapter1> a;
			if (f->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND || !a) {
				break;
			}
			out.push_back(describe(a.Get(), i));
		}
	} catch (...) {
	}
	return out;
}

std::optional<AdapterInfo> adapterByIndex(uint32_t index)
{
	try {
		if (index >= kMaxAdapters) {
			return std::nullopt;
		}
		ComPtr<IDXGIFactory1> f = factory();
		ComPtr<IDXGIAdapter1> a;
		if (!f || FAILED(f->EnumAdapters1(index, &a)) || !a) {
			return std::nullopt;
		}
		return describe(a.Get(), index);
	} catch (...) {
		return std::nullopt;
	}
}

std::optional<AdapterInfo> adapterByLuid(const AdapterLuid &luid)
{
	for (const AdapterInfo &a : listAdapters()) {
		if (a.luid == luid) {
			return a;
		}
	}
	return std::nullopt;
}

struct VideoMemoryReader::Impl {
	ComPtr<IDXGIAdapter3> adapter;
};

VideoMemoryReader::VideoMemoryReader(const AdapterLuid &luid)
{
	try {
		impl_ = std::make_unique<Impl>();
		ComPtr<IDXGIFactory1> f = factory();
		ComPtr<IDXGIFactory4> f4;
		if (!f || FAILED(f.As(&f4))) {
			return;
		}
		LUID l;
		l.HighPart = luid.high;
		l.LowPart = luid.low;
		f4->EnumAdapterByLuid(l, IID_PPV_ARGS(&impl_->adapter));
	} catch (...) {
	}
}

VideoMemoryReader::~VideoMemoryReader() = default;

std::optional<VideoMemory> VideoMemoryReader::read()
{
	try {
		if (!impl_ || !impl_->adapter) {
			return std::nullopt;
		}
		DXGI_QUERY_VIDEO_MEMORY_INFO info{};
		if (FAILED(impl_->adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
			return std::nullopt;
		}
		constexpr double kMiB = 1024.0 * 1024.0;
		VideoMemory m;
		m.usedMB = static_cast<double>(info.CurrentUsage) / kMiB;
		m.budgetMB = static_cast<double>(info.Budget) / kMiB;
		return m;
	} catch (...) {
		return std::nullopt;
	}
}

} // namespace cf::guard
