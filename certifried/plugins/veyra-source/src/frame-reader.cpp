#include "frame-reader.hpp"

#include "core/control-rules.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <array>

using Microsoft::WRL::ComPtr;

namespace cf::veyra {

namespace {

std::wstring headerName(const std::string &s)
{
	return L"Local\\CertiFriedVeyra-" + std::wstring(s.begin(), s.end());
}
std::wstring textureName(const std::string &s, unsigned i)
{
	return L"Local\\CertiFriedVeyraTex" + std::to_wstring(i) + L"-" + std::wstring(s.begin(), s.end());
}
std::wstring fenceName(const std::string &s)
{
	return L"Local\\CertiFriedVeyraFence-" + std::wstring(s.begin(), s.end());
}

uint32_t load32(const volatile uint32_t &v)
{
	return static_cast<uint32_t>(ReadAcquire(reinterpret_cast<const volatile LONG *>(&v)));
}
uint64_t load64(const volatile uint64_t &v)
{
	return static_cast<uint64_t>(ReadAcquire64(reinterpret_cast<const volatile LONG64 *>(&v)));
}
void store32(volatile uint32_t &v, uint32_t x)
{
	InterlockedExchange(reinterpret_cast<volatile LONG *>(&v), static_cast<LONG>(x));
}

} // namespace

struct FenceOpener {
	ComPtr<ID3D12Device> device;
};

std::shared_ptr<FenceOpener> makeFenceOpener(const Luid &adapter)
{
	try {
		ComPtr<IDXGIFactory4> factory;
		if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
			return nullptr;
		}
		LUID luid;
		luid.LowPart = adapter.low;
		luid.HighPart = adapter.high;
		ComPtr<IDXGIAdapter1> a;
		if (FAILED(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&a)))) {
			return nullptr;
		}
		auto opener = std::make_shared<FenceOpener>();
		if (FAILED(D3D12CreateDevice(a.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&opener->device)))) {
			return nullptr;
		}
		return opener;
	} catch (...) {
		return nullptr;
	}
}

struct FrameReader::State {
	// Graphics thread only.
	std::string session; // the session the objects below belong to
	HANDLE mapping = nullptr;
	volatile RawHeader *header = nullptr;
	ComPtr<ID3D11Fence> fence;
	std::array<ComPtr<ID3D11Texture2D>, kSlots> textures;
	uint32_t texWidth = 0, texHeight = 0;
	ComPtr<ID3D11Query> copyDone; // the last copy's event query
	bool copyPending = false;
	uint32_t heldSlot = kNoSlot;
	// Interfaces of the caller's device and context, looked up again when the device changes.
	ID3D11Device *deviceSeen = nullptr;
	ComPtr<ID3D11Device1> device1;
	ComPtr<ID3D11Device5> device5;
	ComPtr<ID3D11DeviceContext4> context4;
	// The producer's process (SYNCHRONIZE): its pid cannot be reused while this is open.
	HANDLE producer = nullptr;
	uint32_t producerPid = 0;
	FrameTimer timer;
	uint64_t lastCopied = 0; // frameCounter of the last frame copied in this session
	int64_t nextObjectTry = INT64_MIN; // after a failed open of the fence and textures: not before this
	HeaderVerdict verdict = HeaderVerdict::NotReady;
	uint32_t status = kStatusNoSignal;
	std::string statusText;
	uint32_t width = 0, height = 0;

	void closeObjects()
	{
		fence.Reset();
		for (auto &t : textures) {
			t.Reset();
		}
		texWidth = texHeight = 0;
		copyDone.Reset();
		copyPending = false;
	}

	void closeHeader()
	{
		if (header) {
			// Give the slot back: the producer may use every slot again.
			store32(header->readerSlot, kNoSlot);
			UnmapViewOfFile(const_cast<RawHeader *>(header));
		}
		header = nullptr;
		heldSlot = kNoSlot;
		if (mapping) {
			CloseHandle(mapping);
		}
		mapping = nullptr;
		if (producer) {
			CloseHandle(producer);
		}
		producer = nullptr;
		producerPid = 0;
	}

	void closeAll()
	{
		closeObjects();
		closeHeader();
	}

	int objectCount() const
	{
		int n = header ? 1 : 0;
		n += fence ? 1 : 0;
		for (const auto &t : textures) {
			n += t ? 1 : 0;
		}
		return n;
	}

	bool openHeader()
	{
		if (!validSession(session)) {
			return false;
		}
		mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, headerName(session).c_str());
		if (!mapping) {
			return false;
		}
		header = static_cast<volatile RawHeader *>(
			MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(RawHeader)));
		if (!header) {
			CloseHandle(mapping);
			mapping = nullptr;
			return false;
		}
		// The mapping must really be a header's size (a foreign object with this name could be smaller).
		MEMORY_BASIC_INFORMATION mbi{};
		if (!VirtualQuery(const_cast<RawHeader *>(header), &mbi, sizeof(mbi)) || mbi.RegionSize < sizeof(RawHeader)) {
			UnmapViewOfFile(const_cast<RawHeader *>(header));
			header = nullptr;
			CloseHandle(mapping);
			mapping = nullptr;
			return false;
		}
		return true;
	}

	HeaderSnapshot snapshot() const
	{
		HeaderSnapshot h;
		h.magic = load32(header->magic);
		h.version = load32(header->version);
		h.width = load32(header->width);
		h.height = load32(header->height);
		h.dxgiFormat = load32(header->dxgiFormat);
		h.adapter.low = load32(header->luidLow);
		h.adapter.high = static_cast<int32_t>(load32(reinterpret_cast<const volatile uint32_t &>(header->luidHigh)));
		h.frameCounter = load64(header->frameCounter);
		h.latestSlot = load32(header->latestSlot);
		h.producerAlive = load32(header->producerAlive);
		h.status = load32(header->status);
		char text[sizeof(header->statusText)];
		for (std::size_t i = 0; i < sizeof(text); ++i) {
			text[i] = header->statusText[i];
		}
		h.statusText = safeStatusText(text, sizeof(text));
		return h;
	}

	// Whether the process `pid` runs. Unknown (cannot open it for another reason than "gone") counts as running:
	// a stalled header then shows the status frame through the timer anyway.
	bool producerRunning(uint32_t pid)
	{
		if (pid == 0) {
			return false;
		}
		if (pid != producerPid) {
			if (producer) {
				CloseHandle(producer);
			}
			producer = OpenProcess(SYNCHRONIZE, FALSE, pid);
			producerPid = pid;
			if (!producer) {
				return GetLastError() != ERROR_INVALID_PARAMETER;
			}
		}
		return !producer || WaitForSingleObject(producer, 0) == WAIT_TIMEOUT;
	}

	bool deviceInterfaces(ID3D11Device *device, ID3D11DeviceContext *context)
	{
		if (device != deviceSeen) {
			closeObjects(); // objects opened on another device are useless
			device1.Reset();
			device5.Reset();
			context4.Reset();
			deviceSeen = device;
			if (device) {
				device->QueryInterface(IID_PPV_ARGS(&device1));
				device->QueryInterface(IID_PPV_ARGS(&device5));
			}
		}
		if (!context4 && context) {
			context->QueryInterface(IID_PPV_ARGS(&context4));
		}
		return device1 && device5 && context4;
	}

	// Step 1: the fence first, then all three textures; they must be the header's size and format.
	bool openObjects(FenceOpener *opener, const HeaderSnapshot &h)
	{
		closeObjects();
		if (!opener || !opener->device) {
			return false;
		}
		HANDLE fh = nullptr;
		if (FAILED(opener->device->OpenSharedHandleByName(fenceName(session).c_str(), GENERIC_ALL, &fh))) {
			return false;
		}
		const HRESULT hr = device5->OpenSharedFence(fh, IID_PPV_ARGS(&fence));
		CloseHandle(fh);
		if (FAILED(hr)) {
			closeObjects();
			return false;
		}
		for (unsigned i = 0; i < kSlots; ++i) {
			if (FAILED(device1->OpenSharedResourceByName(textureName(session, i).c_str(),
								     DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
								     IID_PPV_ARGS(&textures[i])))) {
				closeObjects();
				return false;
			}
			D3D11_TEXTURE2D_DESC d{};
			textures[i]->GetDesc(&d);
			if (d.Width != h.width || d.Height != h.height || d.Format != DXGI_FORMAT_R8G8B8A8_UNORM ||
			    d.MipLevels != 1 || d.ArraySize != 1 || d.SampleDesc.Count != 1) {
				closeObjects();
				return false;
			}
		}
		texWidth = h.width;
		texHeight = h.height;
		D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
		deviceSeen->CreateQuery(&qd, &copyDone);
		return true;
	}

	// Step 2 (sharedFrameAcquire): readerSlot = latestSlot, again if frameCounter moved.
	bool acquire(uint32_t &slot, uint64_t &value, uint64_t &counter)
	{
		for (int attempt = 0; attempt < 8; ++attempt) {
			counter = load64(header->frameCounter);
			const uint32_t latest = load32(header->latestSlot);
			if (latest >= kSlots) {
				return false;
			}
			store32(header->readerSlot, latest);
			heldSlot = latest;
			if (load64(header->frameCounter) != counter || load32(header->latestSlot) != latest) {
				continue;
			}
			slot = latest;
			value = load64(header->fenceValue[latest]);
			return true;
		}
		return false;
	}

	// The previous copy has finished on the GPU (or there is none).
	bool previousCopyDone(ID3D11DeviceContext *context)
	{
		if (!copyPending || !copyDone) {
			return true;
		}
		BOOL done = FALSE;
		if (context->GetData(copyDone.Get(), &done, sizeof(done), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && done) {
			copyPending = false;
			return true;
		}
		return false;
	}
};

FrameReader::FrameReader() : s_(std::make_unique<State>()) {}

FrameReader::~FrameReader()
{
	s_->closeAll();
}

void FrameReader::setSession(const std::string &session)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (session != session_) {
		session_ = session;
		sessionChanged_ = true;
	}
}

std::string FrameReader::session() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return session_;
}

void FrameReader::setFenceOpener(std::shared_ptr<FenceOpener> opener)
{
	std::lock_guard<std::mutex> lock(mutex_);
	opener_ = std::move(opener);
}

void FrameReader::releaseAll()
{
	s_->closeAll();
	s_->deviceSeen = nullptr;
	s_->device1.Reset();
	s_->device5.Reset();
	s_->context4.Reset();
}

int FrameReader::openObjects() const
{
	return s_->objectCount();
}

ReaderStep FrameReader::step(ID3D11Device *device, ID3D11DeviceContext *context, const Luid &obsAdapter, int64_t nowMs,
			     const std::function<ID3D11Texture2D *(uint32_t, uint32_t)> &destFor)
{
	State &s = *s_;
	std::shared_ptr<FenceOpener> opener;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (sessionChanged_) {
			sessionChanged_ = false;
			s.closeAll();
			s.session = session_;
			s.timer.reset();
			s.lastCopied = 0;
			s.verdict = HeaderVerdict::NotReady;
			s.statusText.clear();
			s.status = kStatusNoSignal;
			s.width = s.height = 0;
			s.nextObjectTry = INT64_MIN;
		}
		opener = opener_;
	}
	ReaderStep out;
	const bool haveDevice = s.deviceInterfaces(device, context);

	if (!s.header && s.timer.shouldTryOpen(nowMs)) {
		if (s.openHeader()) {
			++opens_;
		}
	}

	bool live = false;
	if (s.header) {
		// Final review m1: an Unknown or AdapterMismatch verdict is acted on only when a second read agrees.
		const CheckedHeader checked = readCheckedHeader([&s]() { return s.snapshot(); }, obsAdapter,
								[&s](uint32_t pid) { return s.producerRunning(pid); });
		const HeaderSnapshot &h = checked.snapshot;
		s.verdict = checked.verdict;
		live = verdictLive(s.verdict);
		switch (s.verdict) {
		case HeaderVerdict::ProducerGone:
		case HeaderVerdict::Unknown:
		case HeaderVerdict::AdapterMismatch:
			// Nothing of this producer can be shown: every handle goes at once, retried every 2 s.
			s.closeAll();
			s.timer.producerLost(nowMs);
			s.statusText.clear();
			break;
		case HeaderVerdict::NotReady:
			break;
		case HeaderVerdict::NoObjects:
			s.closeObjects();
			break;
		case HeaderVerdict::Ready:
			break;
		}
		if (live) {
			s.status = h.status;
			s.statusText = h.statusText;
			s.width = h.width;
			s.height = h.height;
		}
		// A fresh frame to copy (frame numbers only grow within a session).
		if (s.verdict == HeaderVerdict::Ready && haveDevice && h.latestSlot != kNoSlot && h.frameCounter > s.lastCopied &&
		    s.previousCopyDone(context)) {
			for (int attempt = 0; attempt < 2; ++attempt) {
				if (!s.fence) {
					// After stale objects the re-open is at once (attempt 1); a failed open waits 2 s.
					if (attempt == 0 && nowMs < s.nextObjectTry) {
						break;
					}
					if (!s.openObjects(opener.get(), h)) {
						s.nextObjectTry = nowMs + kRetryOpenMs;
						break;
					}
					++opens_;
				}
				uint32_t slot = kNoSlot;
				uint64_t value = 0, counter = 0;
				if (!s.acquire(slot, value, counter)) {
					break;
				}
				// Step 3: the CPU check, and the textures still the header's size.
				const HeaderSnapshot now = s.snapshot();
				if (s.fence->GetCompletedValue() < value || now.width != s.texWidth || now.height != s.texHeight) {
					s.closeObjects();
					if (attempt == 1) {
						s.nextObjectTry = nowMs + kRetryOpenMs; // stale again right after opening
					}
					continue;
				}
				ID3D11Texture2D *dest = destFor ? destFor(s.texWidth, s.texHeight) : nullptr;
				if (!dest) {
					break;
				}
				// Step 4: already reached, so the wait never blocks the GPU.
				if (FAILED(s.context4->Wait(s.fence.Get(), value))) {
					break;
				}
				context->CopyResource(dest, s.textures[slot].Get());
				if (s.copyDone) {
					context->End(s.copyDone.Get());
					s.copyPending = true;
				}
				s.lastCopied = counter;
				s.timer.frameCopied(nowMs);
				out.copied = true;
				++copied_;
				break;
			}
		}
		// The status frame because frames stopped while the producer runs: its GPU objects go (the header stays, to
		// follow its status text); they are opened again with its next frame.
		if (live && s.timer.display(nowMs) == Display::Status && s.fence) {
			s.closeObjects();
		}
	}

	out.verdict = s.verdict;
	out.display = s.timer.display(nowMs);
	out.width = s.width;
	out.height = s.height;
	out.status = live ? s.status : kStatusNoSignal;
	out.statusText = live ? s.statusText : std::string();
	out.live = live;
	return out;
}

} // namespace cf::veyra
