// frame-reader (Task 5.4): the Veyra source's D3D11 side (src/frame-reader.cpp) against the test producer
// (cf-veyra-test-producer, the fork's producer protocol on D3D12) in another process: open, wait and copy into the
// source's own texture (the colour read back), the frames advancing, a producer that pauses, a clean stop, a producer
// killed mid-frame (Review Focus 5: handles released, nothing crashes, last frame then the status frame), new objects at
// a new size, a new session, a header naming another graphics card, no producer at all, and (Task 5.5b) the fork's
// initial header with a status before the first objects. On WARP always, and on the first hardware adapter as well
// when there is one (CI runners have none).

#include "frame-reader.hpp"

#include "check.hpp"

#include <windows.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <string>

using Microsoft::WRL::ComPtr;
using namespace cf::veyra;

namespace {

int64_t nowMs()
{
	return static_cast<int64_t>(GetTickCount64());
}

std::string newSession()
{
	static unsigned n = 0;
	LARGE_INTEGER t{};
	QueryPerformanceCounter(&t);
	char buf[17];
	std::snprintf(buf, sizeof(buf), "%08X%08X", GetCurrentProcessId() ^ static_cast<unsigned>(t.LowPart),
		      (++n) * 2654435761u);
	return buf;
}

// The producer process, with its stdout read for the "ready" line.
struct ProducerProcess {
	PROCESS_INFORMATION pi{};
	HANDLE out = nullptr;
	Luid luid;

	bool start(const std::string &args)
	{
		SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
		HANDLE readEnd = nullptr, writeEnd = nullptr;
		if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) {
			return false;
		}
		SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
		STARTUPINFOA si{sizeof(si)};
		si.dwFlags = STARTF_USESTDHANDLES;
		si.hStdOutput = writeEnd;
		si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
		si.hStdInput = nullptr;
		std::string cmd = std::string("\"") + CF_VEYRA_TEST_PRODUCER + "\" " + args;
		const BOOL ok = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
					       nullptr, &si, &pi);
		CloseHandle(writeEnd);
		if (!ok) {
			CloseHandle(readEnd);
			return false;
		}
		out = readEnd;
		// "ready <low> <high>\n" within 20 s.
		std::string line;
		const ULONGLONG until = GetTickCount64() + 20000;
		while (GetTickCount64() < until) {
			DWORD avail = 0;
			if (!PeekNamedPipe(out, nullptr, 0, nullptr, &avail, nullptr)) {
				return false;
			}
			if (!avail) {
				Sleep(10);
				continue;
			}
			char c = 0;
			DWORD got = 0;
			if (!ReadFile(out, &c, 1, &got, nullptr) || !got) {
				return false;
			}
			if (c == '\n') {
				unsigned low = 0, high = 0;
				if (std::sscanf(line.c_str(), "ready %x %x", &low, &high) != 2) {
					return false;
				}
				luid = {low, static_cast<int32_t>(high)};
				return true;
			}
			line += c;
		}
		return false;
	}
	void kill()
	{
		if (pi.hProcess) {
			TerminateProcess(pi.hProcess, 9);
			WaitForSingleObject(pi.hProcess, 10000);
		}
	}
	bool exited(DWORD waitMs = 0) const { return WaitForSingleObject(pi.hProcess, waitMs) == WAIT_OBJECT_0; }
	~ProducerProcess()
	{
		kill();
		if (pi.hProcess) {
			CloseHandle(pi.hProcess);
			CloseHandle(pi.hThread);
		}
		if (out) {
			CloseHandle(out);
		}
	}
};

// The source's side: OBS's device stands in as a plain D3D11 device, and the source's gs_texture as a DEFAULT
// R8G8B8A8_TYPELESS texture (what gs_texture_create(GS_RGBA) makes).
struct Consumer {
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	ComPtr<ID3D11Texture2D> dest;
	uint32_t w = 0, h = 0;
	Luid luid;
	FrameReader reader;

	bool create(IDXGIAdapter1 *adapter)
	{
		if (FAILED(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
					     nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) {
			return false;
		}
		DXGI_ADAPTER_DESC1 d{};
		adapter->GetDesc1(&d);
		luid = {static_cast<uint32_t>(d.AdapterLuid.LowPart), static_cast<int32_t>(d.AdapterLuid.HighPart)};
		reader.setFenceOpener(makeFenceOpener(luid));
		return true;
	}

	ID3D11Texture2D *destFor(uint32_t width, uint32_t height)
	{
		if (!dest || width != w || height != h) {
			dest.Reset();
			D3D11_TEXTURE2D_DESC td{};
			td.Width = width;
			td.Height = height;
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_DEFAULT;
			td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			if (FAILED(device->CreateTexture2D(&td, nullptr, &dest))) {
				return nullptr;
			}
			w = width;
			h = height;
		}
		return dest.Get();
	}

	// One OBS frame: the source's render, then OBS's Present, which flushes the immediate context.
	ReaderStep step()
	{
		const ReaderStep s = reader.step(device.Get(), context.Get(), luid, nowMs(),
						 [this](uint32_t width, uint32_t height) { return destFor(width, height); });
		context->Flush();
		return s;
	}

	// Steps every ~16 ms (a 60 fps render loop) until `done` or `ms` pass.
	template<class F> ReaderStep stepUntil(F done, DWORD ms)
	{
		ReaderStep s;
		const ULONGLONG until = GetTickCount64() + ms;
		do {
			s = step();
			if (done(s)) {
				return s;
			}
			Sleep(16);
		} while (GetTickCount64() < until);
		return s;
	}

	// The centre texel of the source's texture, RRGGBBAA.
	uint32_t centre()
	{
		if (!dest) {
			return 0;
		}
		D3D11_TEXTURE2D_DESC d{};
		dest->GetDesc(&d);
		d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		d.Usage = D3D11_USAGE_STAGING;
		d.BindFlags = 0;
		d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ComPtr<ID3D11Texture2D> staging;
		if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) {
			return 0;
		}
		context->CopyResource(staging.Get(), dest.Get());
		D3D11_MAPPED_SUBRESOURCE m{};
		if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) {
			return 0;
		}
		const auto *p = static_cast<const uint8_t *>(m.pData) + static_cast<size_t>(d.Height / 2) * m.RowPitch +
				static_cast<size_t>(d.Width / 2) * 4;
		const uint32_t rgba = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
		context->Unmap(staging.Get(), 0);
		return rgba;
	}
};

bool namesGone(const std::string &session)
{
	const std::string name = "Local\\CertiFriedVeyra-" + session;
	HANDLE h = OpenFileMappingA(FILE_MAP_READ, FALSE, name.c_str());
	if (h) {
		CloseHandle(h);
		return false;
	}
	return true;
}

std::string adapterArg(int index)
{
	return index < 0 ? "warp" : std::to_string(index);
}

void basicAndKilled(IDXGIAdapter1 *adapter, int index)
{
	Consumer c;
	CHECK(c.create(adapter));
	const std::string session = newSession();
	ProducerProcess p;
	CHECK(p.start("--session " + session + " --width 64 --height 36 --color 30C060FF --fps 60 --adapter " +
		      adapterArg(index)));
	CHECK(p.luid == c.luid);
	c.reader.setSession(session);
	ReaderStep s = c.stepUntil([](const ReaderStep &r) { return r.copied; }, 10000);
	CHECK(s.copied);
	CHECK(s.verdict == HeaderVerdict::Ready);
	CHECK(s.display == Display::Frame);
	CHECK(s.width == 64 && s.height == 36);
	CHECK(s.live);
	CHECK(c.w == 64 && c.h == 36); // the source's texture is the header's size
	CHECK(c.centre() == 0x30C060FF);
	CHECK(c.reader.openObjects() == 5);
	// Frames keep advancing.
	const uint64_t before = c.reader.framesCopied();
	c.stepUntil([](const ReaderStep &) { return false; }, 1000);
	CHECK(c.reader.framesCopied() >= before + 10);

	// Killed while publishing: released at once, the last frame stays, then the status frame 2 s later.
	p.kill();
	CHECK(p.exited(5000));
	s = c.stepUntil([](const ReaderStep &r) { return r.verdict == HeaderVerdict::ProducerGone; }, 3000);
	CHECK(s.verdict == HeaderVerdict::ProducerGone);
	CHECK(s.display == Display::LastFrame);
	CHECK(!s.live);
	CHECK(c.reader.openObjects() == 0);
	CHECK(namesGone(session)); // nothing of ours keeps the dead producer's objects
	CHECK(c.centre() == 0x30C060FF);
	s = c.stepUntil([](const ReaderStep &r) { return r.display == Display::Status; }, 3500);
	CHECK(s.display == Display::Status);
	CHECK(c.reader.openObjects() == 0);
	// Retrying every 2 s finds nothing and stays calm.
	s = c.stepUntil([](const ReaderStep &) { return false; }, 2500);
	CHECK(s.display == Display::Status && c.reader.openObjects() == 0);
}

void pauseAndCleanStop(IDXGIAdapter1 *adapter, int index)
{
	Consumer c;
	CHECK(c.create(adapter));
	const std::string session = newSession();
	ProducerProcess p;
	// 5 frames, then the producer stays without publishing (a paused Veyra), then stops cleanly after 6 s.
	CHECK(p.start("--session " + session + " --frames 5 --exit-after-ms 6000 --status 1 --status-text \"No signal\" --adapter " +
		      adapterArg(index)));
	c.reader.setSession(session);
	ReaderStep s = c.stepUntil([](const ReaderStep &r) { return r.copied; }, 10000);
	CHECK(s.copied);
	s = c.stepUntil([](const ReaderStep &r) { return r.display == Display::LastFrame; }, 3000);
	CHECK(s.display == Display::LastFrame && s.live);
	s = c.stepUntil([](const ReaderStep &r) { return r.display == Display::Status; }, 3000);
	CHECK(s.display == Display::Status);
	CHECK(s.statusText == "No signal");
	CHECK(s.live);
	// The GPU objects are released; the header stays to follow the producer's status.
	CHECK(c.reader.openObjects() == 1);
	// No flapping: the old frame is never shown again.
	s = c.stepUntil([](const ReaderStep &r) { return r.display != Display::Status; }, 2500);
	CHECK(s.display == Display::Status);
	// The clean stop (producerAlive 0).
	s = c.stepUntil([](const ReaderStep &r) { return r.verdict == HeaderVerdict::ProducerGone; }, 6000);
	CHECK(s.verdict == HeaderVerdict::ProducerGone && !s.live);
	CHECK(c.reader.openObjects() == 0);
	CHECK(p.exited(5000));
}

void resizeAndSession(IDXGIAdapter1 *adapter, int index)
{
	Consumer c;
	CHECK(c.create(adapter));
	const std::string session = newSession();
	ProducerProcess p;
	CHECK(p.start("--session " + session +
		      " --width 64 --height 36 --resize-after 30 --new-width 80 --new-height 48 --color2 C03060FF --adapter " +
		      adapterArg(index)));
	c.reader.setSession(session);
	ReaderStep s = c.stepUntil([](const ReaderStep &r) { return r.copied && r.width == 80; }, 10000);
	CHECK(s.copied && s.width == 80 && s.height == 48);
	CHECK(c.w == 80 && c.h == 48);
	CHECK(c.centre() == 0xC03060FF);
	CHECK(c.reader.opens() >= 2);

	// A new session: the old one's objects go, the status frame shows until the new producer's first frame.
	const std::string session2 = newSession();
	ProducerProcess p2;
	CHECK(p2.start("--session " + session2 + " --width 32 --height 32 --color 102030FF --adapter " + adapterArg(index)));
	c.reader.setSession(session2);
	s = c.step();
	CHECK(s.display == Display::Status || s.copied);
	s = c.stepUntil([](const ReaderStep &r) { return r.copied; }, 10000);
	CHECK(s.copied && s.width == 32 && c.centre() == 0x102030FF);
	// Leaving the session closes everything.
	c.reader.setSession("");
	s = c.step();
	CHECK(c.reader.openObjects() == 0);
	CHECK(s.display == Display::Status);
}

void otherAdapterAndNothing(IDXGIAdapter1 *adapter, int index)
{
	Consumer c;
	CHECK(c.create(adapter));
	const std::string session = newSession();
	ProducerProcess p;
	CHECK(p.start("--session " + session + " --luid-override 0000ABCD:00000077 --adapter " + adapterArg(index)));
	c.reader.setSession(session);
	ReaderStep s = c.stepUntil([](const ReaderStep &r) { return r.verdict == HeaderVerdict::AdapterMismatch; }, 5000);
	CHECK(s.verdict == HeaderVerdict::AdapterMismatch);
	CHECK(s.display == Display::Status && !s.copied);
	CHECK(c.reader.openObjects() == 0);
	CHECK(c.reader.framesCopied() == 0);

	// No producer at all.
	Consumer none;
	CHECK(none.create(adapter));
	none.reader.setSession(newSession());
	s = none.step();
	CHECK(s.verdict == HeaderVerdict::NotReady && s.display == Display::Status && none.reader.openObjects() == 0);
	// A malformed session never opens anything.
	none.reader.setSession("not-hex!");
	s = none.step();
	CHECK(s.verdict == HeaderVerdict::NotReady && none.reader.openObjects() == 0);
}

// Task 5.5b: the header in the fork's initial state (format set, size 0, no slot) with a status, as while the owner's
// Veyra window holds the device: a live header with its own words, never "does not match"; then the first objects and
// frames arrive and the picture shows.
void statusBeforeObjects(IDXGIAdapter1 *adapter, int index)
{
	const std::string busy = "Veyra's window is open. Close it to use Veyra inside CertiFried Studio.";
	Consumer c;
	CHECK(c.create(adapter));
	const std::string session = newSession();
	ProducerProcess p;
	CHECK(p.start("--session " + session + " --objects-after-ms 3000 --status 2 --status-text \"" + busy +
		      "\" --color 30C060FF --adapter " + adapterArg(index)));
	c.reader.setSession(session);
	ReaderStep s = c.stepUntil([](const ReaderStep &r) { return r.verdict != HeaderVerdict::NotReady; }, 2000);
	CHECK(s.verdict == HeaderVerdict::NoObjects);
	CHECK(s.live && s.display == Display::Status && !s.copied);
	CHECK(s.status == kStatusDeviceBusy && s.statusText == busy);
	CHECK(s.width == 0 && s.height == 0);
	CHECK(c.reader.openObjects() == 1); // the header only
	// What the source draws for it (veyra-source.cpp render()).
	StatusInputs in;
	setHeaderInputs(in, s.verdict, s.live, s.statusText);
	in.child = ChildState::Ready;
	CHECK(statusFrameText(in) == busy);
	// It stays so, calmly, until the objects come.
	s = c.stepUntil([](const ReaderStep &r) { return r.verdict != HeaderVerdict::NoObjects; }, 1000);
	CHECK(s.verdict == HeaderVerdict::NoObjects && s.statusText == busy);
	// Then the first frames.
	s = c.stepUntil([](const ReaderStep &r) { return r.copied; }, 10000);
	CHECK(s.copied && s.verdict == HeaderVerdict::Ready && s.width == 64 && s.height == 36);
	CHECK(c.centre() == 0x30C060FF);
}

void run(IDXGIAdapter1 *adapter, int index)
{
	DXGI_ADAPTER_DESC1 d{};
	adapter->GetDesc1(&d);
	std::printf("adapter: %ls\n", d.Description);
	basicAndKilled(adapter, index);
	pauseAndCleanStop(adapter, index);
	resizeAndSession(adapter, index);
	otherAdapterAndNothing(adapter, index);
	statusBeforeObjects(adapter, index);
}

} // namespace

int main()
{
	ComPtr<IDXGIFactory4> factory;
	if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
		std::fprintf(stderr, "no DXGI factory\n");
		return 1;
	}
	ComPtr<IDXGIAdapter1> warp;
	CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))));
	if (warp) {
		run(warp.Get(), -1);
	}
	ComPtr<IDXGIAdapter1> first;
	if (SUCCEEDED(factory->EnumAdapters1(0, &first))) {
		DXGI_ADAPTER_DESC1 d{};
		first->GetDesc1(&d);
		if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
			run(first.Get(), 0);
		}
	}
	return CHECK_RESULT();
}
