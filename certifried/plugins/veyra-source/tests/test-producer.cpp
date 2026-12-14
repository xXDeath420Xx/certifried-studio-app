// cf-veyra-test-producer (Task 5.4, tests only, never shipped): the producer side of headless Veyra's shared-texture
// output, so the Veyra source's D3D11 reader can be tested without Veyra. It follows the fork's protocol exactly
// (veyra-fork include/veyra/engine/SharedFrameHeader.h; src/engine/SharedTextureOutput.cpp for the objects) and is
// modelled on the fork's Task 5.1 test helper (tests/unit/SharedTextureOutputTests.cpp, Producer). The fork's sink
// itself needs Veyra's compiled shaders and base library, which this repo does not build, so its publish steps are
// repeated here with a clear instead of the sink's compute pass:
//   - the header Local\CertiFriedVeyra-<session> as the fork's start() writes it: version, size 0, R8G8B8A8_UNORM, a
//     zero LUID, no slot, pid, status, and magic last; then, with the first objects, their size and adapter LUID;
//   - three D3D12_HEAP_FLAG_SHARED R8G8B8A8_UNORM textures with ALLOW_RENDER_TARGET, Local\CertiFriedVeyraTex<i>-<s>,
//     and a D3D12_FENCE_FLAG_SHARED fence Local\CertiFriedVeyraFence-<s>;
//   - each frame: a slot that is neither latestSlot nor readerSlot is cleared to the colour on the GPU; after the GPU
//     finished, the shared fence is signalled to n from the CPU, then fenceValue[slot]=n, latestSlot=slot,
//     frameCounter=n (each store a full barrier).
//
//   cf-veyra-test-producer --session <16 hex> [--width 64] [--height 36] [--color RRGGBBAA] [--fps 60]
//       [--adapter warp|<index>] [--adapter-luid <low hex>:<high hex>] [--luid-override <low hex>:<high hex>]
//       [--frames <n>] [--exit-after-ms <ms>]
//       [--resize-after <n> --new-width <w> --new-height <h> --color2 RRGGBBAA] [--status <0..3>] [--status-text <t>]
//       [--objects-after-ms <ms>]
//
// stdout: "ready <luid low hex> <luid high hex>" once the header and the first objects exist, then nothing. With
// --objects-after-ms the line comes once the header exists, and the objects follow that many ms later (the header stays
// in the fork's initial state until then, as while the Veyra window holds the device or the capture is starting).
// --frames stops publishing after n frames (the process stays, like a paused Veyra). --exit-after-ms is a clean stop
// (no slot, producerAlive 0).
// Killing the process is the "producer died" case. Exit code 0, or 2 for bad arguments, 3 for a D3D12 failure.

#include "header-check.hpp"

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>

using Microsoft::WRL::ComPtr;
using namespace cf::veyra;

namespace {

struct Options {
	std::wstring session;
	uint32_t width = 64, height = 36, width2 = 0, height2 = 0;
	uint32_t color = 0x30C060FF, color2 = 0xC03060FF; // RRGGBBAA
	uint32_t fps = 60;
	int adapter = -1; // -1 WARP
	bool adapterByLuid = false; // --adapter-luid: the adapter with this LUID (the smoke test: OBS's)
	Luid adapterLuid;
	bool luidOverride = false; // --luid-override: write this LUID into the header instead of the real one
	Luid luid;
	uint64_t frames = 0, resizeAfter = 0;
	uint32_t exitAfterMs = 0, objectsAfterMs = 0;
	uint32_t status = kStatusOk;
	std::string statusText;
};

bool parseHex32(const wchar_t *s, uint32_t &out)
{
	wchar_t *end = nullptr;
	const unsigned long v = std::wcstoul(s, &end, 16);
	if (!end || *end || end == s) {
		return false;
	}
	out = static_cast<uint32_t>(v);
	return true;
}

bool parse(int argc, wchar_t **argv, Options &o)
{
	for (int i = 1; i < argc; ++i) {
		const std::wstring a = argv[i];
		if (i + 1 >= argc) {
			return false;
		}
		const wchar_t *v = argv[++i];
		if (a == L"--session") {
			o.session = v;
		} else if (a == L"--width") {
			o.width = static_cast<uint32_t>(std::wcstoul(v, nullptr, 10));
		} else if (a == L"--height") {
			o.height = static_cast<uint32_t>(std::wcstoul(v, nullptr, 10));
		} else if (a == L"--new-width") {
			o.width2 = static_cast<uint32_t>(std::wcstoul(v, nullptr, 10));
		} else if (a == L"--new-height") {
			o.height2 = static_cast<uint32_t>(std::wcstoul(v, nullptr, 10));
		} else if (a == L"--color") {
			if (!parseHex32(v, o.color)) {
				return false;
			}
		} else if (a == L"--color2") {
			if (!parseHex32(v, o.color2)) {
				return false;
			}
		} else if (a == L"--fps") {
			o.fps = static_cast<uint32_t>(std::wcstoul(v, nullptr, 10));
		} else if (a == L"--adapter") {
			o.adapter = std::wstring(v) == L"warp" ? -1 : static_cast<int>(std::wcstol(v, nullptr, 10));
		} else if (a == L"--luid-override" || a == L"--adapter-luid") {
			const std::wstring s = v;
			const auto colon = s.find(L':');
			uint32_t low = 0, high = 0;
			if (colon == std::wstring::npos || !parseHex32(s.substr(0, colon).c_str(), low) ||
			    !parseHex32(s.substr(colon + 1).c_str(), high)) {
				return false;
			}
			if (a == L"--adapter-luid") {
				o.adapterByLuid = true;
				o.adapterLuid = {low, static_cast<int32_t>(high)};
			} else {
				o.luidOverride = true;
				o.luid = {low, static_cast<int32_t>(high)};
			}
		} else if (a == L"--frames") {
			o.frames = std::wcstoull(v, nullptr, 10);
		} else if (a == L"--resize-after") {
			o.resizeAfter = std::wcstoull(v, nullptr, 10);
		} else if (a == L"--exit-after-ms") {
			o.exitAfterMs = static_cast<uint32_t>(std::wcstoul(v, nullptr, 10));
		} else if (a == L"--objects-after-ms") {
			o.objectsAfterMs = static_cast<uint32_t>(std::wcstoul(v, nullptr, 10));
		} else if (a == L"--status") {
			o.status = static_cast<uint32_t>(std::wcstoul(v, nullptr, 10));
		} else if (a == L"--status-text") {
			const int n = WideCharToMultiByte(CP_UTF8, 0, v, -1, nullptr, 0, nullptr, nullptr);
			std::string t(n > 0 ? n - 1 : 0, '\0');
			if (n > 1) {
				WideCharToMultiByte(CP_UTF8, 0, v, -1, t.data(), n, nullptr, nullptr);
			}
			o.statusText = t;
		} else {
			return false;
		}
	}
	if (o.session.size() != 16 || o.session.find_first_not_of(L"0123456789abcdefABCDEF") != std::wstring::npos) {
		return false;
	}
	return o.width && o.height && o.width <= 4096 && o.height <= 4096 && o.fps && o.fps <= 1000;
}

void store32(volatile uint32_t &v, uint32_t x)
{
	InterlockedExchange(reinterpret_cast<volatile LONG *>(&v), static_cast<LONG>(x));
}
void store64(volatile uint64_t &v, uint64_t x)
{
	InterlockedExchange64(reinterpret_cast<volatile LONG64 *>(&v), static_cast<LONG64>(x));
}
uint32_t load32(const volatile uint32_t &v)
{
	return static_cast<uint32_t>(ReadAcquire(reinterpret_cast<const volatile LONG *>(&v)));
}

struct Objects {
	std::array<ComPtr<ID3D12Resource>, kSlots> textures;
	std::array<HANDLE, kSlots> textureHandles{};
	ComPtr<ID3D12Fence> fence;
	HANDLE fenceHandle = nullptr;
	ComPtr<ID3D12DescriptorHeap> rtv;
	UINT rtvStep = 0;
	void close()
	{
		for (auto &h : textureHandles) {
			if (h) {
				CloseHandle(h);
			}
			h = nullptr;
		}
		if (fenceHandle) {
			CloseHandle(fenceHandle);
		}
		fenceHandle = nullptr;
		for (auto &t : textures) {
			t.Reset();
		}
		fence.Reset();
		rtv.Reset();
	}
};

struct Producer {
	Options o;
	volatile RawHeader *h = nullptr;
	HANDLE mapping = nullptr;
	ComPtr<ID3D12Device> device;
	ComPtr<ID3D12CommandQueue> queue;
	ComPtr<ID3D12CommandAllocator> allocator;
	ComPtr<ID3D12GraphicsCommandList> list;
	ComPtr<ID3D12Fence> gpuDone;
	uint64_t gpuValue = 0;
	HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	Objects obj;
	uint64_t counter = 0;
	uint32_t width = 0, height = 0, color = 0;

	bool createDevice()
	{
		ComPtr<IDXGIFactory4> factory;
		if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
			return false;
		}
		ComPtr<IDXGIAdapter1> adapter;
		if (o.adapterByLuid) {
			LUID l;
			l.LowPart = o.adapterLuid.low;
			l.HighPart = o.adapterLuid.high;
			if (FAILED(factory->EnumAdapterByLuid(l, IID_PPV_ARGS(&adapter)))) {
				return false;
			}
		} else if (o.adapter < 0) {
			if (FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)))) {
				return false;
			}
		} else if (FAILED(factory->EnumAdapters1(static_cast<UINT>(o.adapter), &adapter))) {
			return false;
		}
		if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
			return false;
		}
		D3D12_COMMAND_QUEUE_DESC qd{};
		qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
		return SUCCEEDED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue))) &&
		       SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
		       SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
							   IID_PPV_ARGS(&list))) &&
		       SUCCEEDED(list->Close()) &&
		       SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gpuDone)));
	}

	Luid adapterLuid() const
	{
		if (o.luidOverride) {
			return o.luid;
		}
		const LUID l = device->GetAdapterLuid();
		return {static_cast<uint32_t>(l.LowPart), static_cast<int32_t>(l.HighPart)};
	}

	bool createHeader()
	{
		const std::wstring name = L"Local\\CertiFriedVeyra-" + o.session;
		mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(RawHeader), name.c_str());
		if (!mapping) {
			return false;
		}
		h = static_cast<volatile RawHeader *>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(RawHeader)));
		if (!h) {
			return false;
		}
		store32(h->version, kVersion);
		// The fork's SharedTextureOutput::start(): no size yet, the format already set, a zero LUID.
		store32(h->width, 0);
		store32(h->height, 0);
		store32(h->dxgiFormat, kFormatR8G8B8A8Unorm);
		store32(h->luidLow, 0);
		InterlockedExchange(reinterpret_cast<volatile LONG *>(&h->luidHigh), 0);
		store32(h->latestSlot, kNoSlot);
		store32(h->readerSlot, kNoSlot);
		store32(h->producerAlive, GetCurrentProcessId());
		store32(h->status, o.status);
		const std::string &t = o.statusText;
		for (size_t i = 0; i < sizeof(h->statusText); ++i) {
			h->statusText[i] = i < t.size() && i < sizeof(h->statusText) - 1 ? t[i] : '\0';
		}
		MemoryBarrier();
		store32(h->magic, kMagic);
		return true;
	}

	// The objects for a size, on the current device. n keeps growing across re-created objects.
	bool createObjects(uint32_t w, uint32_t hgt)
	{
		store32(h->latestSlot, kNoSlot);
		obj.close();
		D3D12_HEAP_PROPERTIES hp{};
		hp.Type = D3D12_HEAP_TYPE_DEFAULT;
		D3D12_RESOURCE_DESC td{};
		td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		td.Width = w;
		td.Height = hgt;
		td.DepthOrArraySize = 1;
		td.MipLevels = 1;
		td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		td.SampleDesc.Count = 1;
		td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
		D3D12_DESCRIPTOR_HEAP_DESC dh{};
		dh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		dh.NumDescriptors = kSlots;
		if (FAILED(device->CreateDescriptorHeap(&dh, IID_PPV_ARGS(&obj.rtv)))) {
			return false;
		}
		obj.rtvStep = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
		for (uint32_t i = 0; i < kSlots; ++i) {
			if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_SHARED, &td, D3D12_RESOURCE_STATE_COMMON,
								   nullptr, IID_PPV_ARGS(&obj.textures[i])))) {
				return false;
			}
			const std::wstring name = L"Local\\CertiFriedVeyraTex" + std::to_wstring(i) + L"-" + o.session;
			if (FAILED(device->CreateSharedHandle(obj.textures[i].Get(), nullptr, GENERIC_ALL, name.c_str(),
							      &obj.textureHandles[i]))) {
				return false;
			}
			D3D12_CPU_DESCRIPTOR_HANDLE at = obj.rtv->GetCPUDescriptorHandleForHeapStart();
			at.ptr += static_cast<SIZE_T>(i) * obj.rtvStep;
			device->CreateRenderTargetView(obj.textures[i].Get(), nullptr, at);
		}
		if (FAILED(device->CreateFence(counter, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&obj.fence)))) {
			return false;
		}
		const std::wstring fenceName = L"Local\\CertiFriedVeyraFence-" + o.session;
		if (FAILED(device->CreateSharedHandle(obj.fence.Get(), nullptr, GENERIC_ALL, fenceName.c_str(),
						      &obj.fenceHandle))) {
			return false;
		}
		width = w;
		height = hgt;
		const Luid l = adapterLuid();
		store32(h->width, w);
		store32(h->height, hgt);
		store32(h->dxgiFormat, kFormatR8G8B8A8Unorm);
		store32(h->luidLow, l.low);
		InterlockedExchange(reinterpret_cast<volatile LONG *>(&h->luidHigh), static_cast<LONG>(l.high));
		return true;
	}

	void waitGpu()
	{
		if (gpuDone->GetCompletedValue() < gpuValue) {
			gpuDone->SetEventOnCompletion(gpuValue, event);
			WaitForSingleObject(event, 10000);
		}
	}

	bool publish()
	{
		const uint32_t latest = load32(h->latestSlot);
		const uint32_t reader = load32(h->readerSlot);
		uint32_t slot = kNoSlot;
		for (uint32_t i = 0; i < kSlots; ++i) {
			if (i != latest && i != reader) {
				slot = i;
				break;
			}
		}
		if (slot == kNoSlot) {
			return false; // dropped, like the sink with no free slot
		}
		allocator->Reset();
		list->Reset(allocator.Get(), nullptr);
		D3D12_RESOURCE_BARRIER b{};
		b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		b.Transition.pResource = obj.textures[slot].Get();
		b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		b.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
		b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
		list->ResourceBarrier(1, &b);
		const float rgba[4] = {((color >> 24) & 0xFF) / 255.0f, ((color >> 16) & 0xFF) / 255.0f,
				       ((color >> 8) & 0xFF) / 255.0f, (color & 0xFF) / 255.0f};
		D3D12_CPU_DESCRIPTOR_HANDLE at = obj.rtv->GetCPUDescriptorHandleForHeapStart();
		at.ptr += static_cast<SIZE_T>(slot) * obj.rtvStep;
		list->ClearRenderTargetView(at, rgba, 0, nullptr);
		std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
		list->ResourceBarrier(1, &b);
		list->Close();
		ID3D12CommandList *lists[] = {list.Get()};
		queue->ExecuteCommandLists(1, lists);
		queue->Signal(gpuDone.Get(), ++gpuValue);
		waitGpu();
		const uint64_t n = ++counter;
		obj.fence->Signal(n); // from the CPU, after the GPU finished the slot
		store64(h->fenceValue[slot], n);
		store32(h->latestSlot, slot);
		store64(h->frameCounter, n);
		return true;
	}

	void cleanStop()
	{
		if (h) {
			store32(h->latestSlot, kNoSlot);
			store32(h->producerAlive, 0);
			store32(h->status, kStatusNoSignal);
		}
		obj.close();
		if (h) {
			UnmapViewOfFile(const_cast<RawHeader *>(h));
		}
		if (mapping) {
			CloseHandle(mapping);
		}
	}
};

} // namespace

int wmain(int argc, wchar_t **argv)
{
	Producer p;
	if (!parse(argc, argv, p.o)) {
		std::fprintf(stderr, "bad arguments\n");
		return 2;
	}
	if (!p.createDevice() || !p.createHeader() || (!p.o.objectsAfterMs && !p.createObjects(p.o.width, p.o.height))) {
		std::fprintf(stderr, "D3D12 setup failed\n");
		return 3;
	}
	p.color = p.o.color;
	const Luid l = p.adapterLuid();
	std::printf("ready %08X %08X\n", l.low, static_cast<uint32_t>(l.high));
	std::fflush(stdout);

	const ULONGLONG started = GetTickCount64();
	if (p.o.objectsAfterMs) {
		// The header alone, in its initial state, until then (a clean stop may come first).
		while (GetTickCount64() - started < p.o.objectsAfterMs) {
			if (p.o.exitAfterMs && GetTickCount64() - started >= p.o.exitAfterMs) {
				p.cleanStop();
				return 0;
			}
			Sleep(10);
		}
		if (!p.createObjects(p.o.width, p.o.height)) {
			std::fprintf(stderr, "D3D12 setup failed\n");
			return 3;
		}
	}
	const DWORD frameMs = 1000 / p.o.fps;
	uint64_t published = 0;
	for (;;) {
		if (p.o.exitAfterMs && GetTickCount64() - started >= p.o.exitAfterMs) {
			p.cleanStop();
			return 0;
		}
		if (!p.o.frames || published < p.o.frames) {
			if (p.o.resizeAfter && published == p.o.resizeAfter && p.o.width2 && p.o.height2) {
				if (!p.createObjects(p.o.width2, p.o.height2)) {
					return 3;
				}
				p.color = p.o.color2;
			}
			if (p.publish()) {
				++published;
			}
		}
		Sleep(frameMs ? frameMs : 1);
	}
}
