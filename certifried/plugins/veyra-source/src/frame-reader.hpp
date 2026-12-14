#pragma once

// The Veyra source's D3D11 side (Task 5.4): reads headless Veyra's frames from the shared header, the three named
// textures and the named fence (veyra-fork include/veyra/engine/SharedFrameHeader.h) into a texture of the caller's, on
// the caller's D3D11 device. No libobs, so tests/frame-reader-test.cpp runs it on WARP against the test producer.
//
// Every step() follows the fork's consumer protocol:
//   1. Objects first: the header mapping (at most every 2 s while it is missing), then, once the header names
//      textures on OBS's adapter, the fence (its NT handle through a D3D12 device's OpenSharedHandleByName, then
//      ID3D11Device5::OpenSharedFence) and all three textures (ID3D11Device1::OpenSharedResourceByName).
//   2. Then the slot: frameCounter, latestSlot, readerSlot = latestSlot, again if frameCounter moved. Only when the
//      previous copy has finished on the GPU (an event query), so the producer never writes a slot still being read.
//   3. Then the CPU check: the fence's completed value must have reached fenceValue[slot], and the opened textures must
//      be the header's size; otherwise the objects are stale: everything is released and opened again once at once,
//      then at most every 2 s. A GPU wait is never queued for a value the CPU has not seen reached.
//   4. ID3D11DeviceContext4::Wait(fence, value) (already reached: never blocks), CopyResource into the caller's texture.
// With the producer gone (producerAlive 0, or its process ended: a SYNCHRONIZE handle is held, so the pid cannot be
// reused), every handle is released at once and readerSlot is given back; the caller's copy is the "last frame" the
// source keeps drawing until the status frame (header-check.hpp FrameTimer).
//
// Threads: step(), releaseAll() and the destructor on the graphics thread (OBS's immediate context is used); the
// session and the fence opener may be set from any thread.

#include "core/header-check.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct ID3D12Device;

namespace cf::veyra {

// A D3D12 device on OBS's adapter, used only to turn the fence's name into an NT handle (D3D11 cannot open a fence by
// name). Made off the graphics thread (it can take a while) by makeFenceOpener(); null when it cannot be made.
struct FenceOpener;
std::shared_ptr<FenceOpener> makeFenceOpener(const Luid &adapter);

struct ReaderStep {
	HeaderVerdict verdict = HeaderVerdict::NotReady; // NotReady while there is no header
	Display display = Display::Status;
	bool copied = false;        // a new frame went into the caller's texture this step
	uint32_t width = 0, height = 0; // the header's size (0 until it names textures)
	uint32_t status = kStatusNoSignal;
	std::string statusText; // the header's (safeStatusText), "" without a header
	bool live = false;      // a header whose producer runs
};

class FrameReader {
public:
	FrameReader();
	~FrameReader();
	FrameReader(const FrameReader &) = delete;
	FrameReader &operator=(const FrameReader &) = delete;

	// Any thread. 16 hex digits, or "" for none. A new session drops the last frame (the status frame shows until
	// the new one's first frame); the objects are released at the next step().
	void setSession(const std::string &session);
	std::string session() const;
	void setFenceOpener(std::shared_ptr<FenceOpener> opener);

	// Graphics thread. `obsAdapter`: the adapter `device` lives on. `destFor(w, h)` returns the caller's texture of
	// exactly w x h (R8G8B8A8 family, DEFAULT usage), or null to skip the copy; it is called only when a frame is
	// about to be copied.
	ReaderStep step(ID3D11Device *device, ID3D11DeviceContext *context, const Luid &obsAdapter, int64_t nowMs,
			const std::function<ID3D11Texture2D *(uint32_t w, uint32_t h)> &destFor);

	// Graphics thread: every handle closed and readerSlot given back (device loss, the source going away).
	void releaseAll();

	// For tests and the smoke vendor: how many of the header, fence and textures are open (0..5).
	int openObjects() const;
	uint64_t framesCopied() const { return copied_; }
	uint64_t opens() const { return opens_; }

private:
	struct State;
	std::unique_ptr<State> s_;
	mutable std::mutex mutex_; // session_, pendingSession_, opener_
	std::string session_;
	bool sessionChanged_ = false;
	std::shared_ptr<FenceOpener> opener_;
	uint64_t copied_ = 0, opens_ = 0;
};

} // namespace cf::veyra
