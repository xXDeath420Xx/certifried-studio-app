#pragma once

// The header of headless Veyra's shared-texture output as the "Veyra (enhanced capture)" source reads it (Task 5.4),
// and the pure rules on it: is the header usable, is the producer still there, when to show the last frame or the
// status frame, and when to release everything and try again. No libobs, no Direct3D: unit tested in
// tests/header-check-test.cpp.
//
// The layout and the consumer protocol are the Veyra fork's include/veyra/engine/SharedFrameHeader.h (Task 5.1). This
// repo does not build against the fork, so the struct is mirrored here field for field; the static_asserts below are
// the fork's own, so a layout change on either side fails to compile instead of reading the wrong bytes.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace cf::veyra {

// The bytes in memory read "CFVY".
constexpr uint32_t kMagic = uint32_t('C') | uint32_t('F') << 8 | uint32_t('V') << 16 | uint32_t('Y') << 24;
constexpr uint32_t kVersion = 1;
constexpr uint32_t kSlots = 3;
constexpr uint32_t kNoSlot = 0xFFFFFFFFu;
constexpr uint32_t kFormatR8G8B8A8Unorm = 28; // DXGI_FORMAT_R8G8B8A8_UNORM
// Our own limit on the texture size the header may name (D3D11's largest 2D texture is 16384).
constexpr uint32_t kMaxSide = 16384;

enum HeaderStatus : uint32_t {
	kStatusOk = 0,
	kStatusNoSignal = 1,
	kStatusDeviceBusy = 2,
	kStatusError = 3,
};

// = veyra::engine::SharedFrameHeader. LUID is {DWORD LowPart; LONG HighPart}.
struct RawHeader {
	uint32_t magic;
	uint32_t version;
	uint32_t width, height;
	uint32_t dxgiFormat;
	uint32_t luidLow;
	int32_t luidHigh;
	uint64_t frameCounter;
	uint32_t latestSlot;
	uint32_t readerSlot; // consumer-owned
	uint64_t fenceValue[kSlots];
	uint32_t producerAlive; // producer pid; 0 after a clean exit
	uint32_t status;
	char statusText[128];
};
static_assert(offsetof(RawHeader, magic) == 0 && offsetof(RawHeader, version) == 4);
static_assert(offsetof(RawHeader, width) == 8 && offsetof(RawHeader, height) == 12);
static_assert(offsetof(RawHeader, dxgiFormat) == 16 && offsetof(RawHeader, luidLow) == 20);
static_assert(offsetof(RawHeader, frameCounter) == 32, "4 bytes of alignment padding follow the LUID");
static_assert(offsetof(RawHeader, latestSlot) == 40 && offsetof(RawHeader, readerSlot) == 44);
static_assert(offsetof(RawHeader, fenceValue) == 48 && offsetof(RawHeader, producerAlive) == 72);
static_assert(offsetof(RawHeader, status) == 76 && offsetof(RawHeader, statusText) == 80);
static_assert(sizeof(RawHeader) == 208);

struct Luid {
	uint32_t low = 0;
	int32_t high = 0;
	bool operator==(const Luid &o) const { return low == o.low && high == o.high; }
	bool operator!=(const Luid &o) const { return !(*this == o); }
	bool zero() const { return low == 0 && high == 0; }
};

// One read of the header (the producer may change it at any time; every field is read once).
struct HeaderSnapshot {
	uint32_t magic = 0, version = 0;
	uint32_t width = 0, height = 0, dxgiFormat = 0;
	Luid adapter;
	uint64_t frameCounter = 0;
	uint32_t latestSlot = kNoSlot;
	uint32_t producerAlive = 0;
	uint32_t status = kStatusNoSignal;
	std::string statusText; // made safe by safeStatusText()
};

// Text from another process made safe to show: up to the first NUL within `size` bytes, invalid UTF-8 bytes and control
// characters replaced by '?', at most `maxBytes` bytes (a UTF-8 sequence is never cut). Never throws.
std::string safeText(const char *bytes, std::size_t size, std::size_t maxBytes);
// statusText from shared memory: safeText of its 128 bytes, at most 127.
std::string safeStatusText(const char *bytes, std::size_t size);

enum class HeaderVerdict {
	NotReady,        // no header yet, or the producer has not finished writing it (magic 0)
	Unknown,         // a header this source does not understand (magic, version, format, size or slot out of range)
	ProducerGone,    // producerAlive is 0 (clean stop) or names a process that is not running
	AdapterMismatch, // the textures live on another graphics card than OBS renders on
	NoObjects,       // fine, but no textures yet: size 0 x 0, format 0 or R8G8B8A8_UNORM, no slot (the fork's header
	                 // from its start until the first frame's objects; its status text says why)
	Ready,           // textures exist: open them and read frames
};

// `producerRunning`: whether the process producerAlive names is running (only asked when producerAlive is not 0).
// `obsAdapter`: the adapter OBS renders on. A zero LUID in the header (objects not made yet) never mismatches.
HeaderVerdict checkHeader(const HeaderSnapshot &h, const Luid &obsAdapter, bool producerRunning);

// Final review m1 (5.5b M1): Unknown and AdapterMismatch close every handle and put "This Veyra build does not
// match..." on screen until the next open 2 s later. The producer writes the header's fields one by one, so a read in
// the middle of a write (the width of the new size, the height of the old) can look like either. Such a verdict counts
// only when a second read gives the same one; otherwise this step is NotReady (nothing changes, the next step reads
// again). `read` takes one snapshot; `running(producerAlive)` is checkHeader's producerRunning, asked only for a
// producerAlive that is not 0. Every other verdict needs one read.
struct CheckedHeader {
	HeaderSnapshot snapshot;
	HeaderVerdict verdict = HeaderVerdict::NotReady;
};
CheckedHeader readCheckedHeader(const std::function<HeaderSnapshot()> &read, const Luid &obsAdapter,
				const std::function<bool(uint32_t)> &running);

// ---- Fresh, last or status frame ------------------------------------------------------------------------------------
//
// The brief's timing: with no fresh frame for 500 ms, or the producer gone, the last frame stays on screen; 2 s after
// that the source draws its dark status frame. With no frame ever copied there is nothing to keep, so the status
// frame shows at once. While nothing is open, opening is tried at most every 2 s.

constexpr int64_t kStaleMs = 500;
constexpr int64_t kStatusAfterMs = 2000;
constexpr int64_t kRetryOpenMs = 2000;

enum class Display {
	Frame,     // a fresh frame was copied within 500 ms
	LastFrame, // stale or producer gone: keep showing the last frame
	Status,    // the dark status frame
};

class FrameTimer {
public:
	// A new frame was copied at `nowMs`.
	void frameCopied(int64_t nowMs);
	// The producer went away (or the objects turned out stale) at `nowMs`; the next frameCopied() clears it.
	void producerLost(int64_t nowMs);
	// A new session: the last frame is forgotten (the status frame shows until a frame arrives) and the next open is
	// tried at once.
	void reset();

	Display display(int64_t nowMs) const;
	bool haveFrame() const { return haveFrame_; }

	// Opening is tried now if nothing was tried in the last 2 s; records the attempt when it says yes.
	bool shouldTryOpen(int64_t nowMs);
	// After a successful open the next failure may try again at once.
	void opened() { lastTry_ = kNever; }

private:
	static constexpr int64_t kNever = INT64_MIN / 2;
	bool haveFrame_ = false;
	int64_t lastFrame_ = kNever;
	int64_t lostAt_ = kNever; // producerLost() time, or kNever
	int64_t lastTry_ = kNever;
};

// ---- The status frame's text ----------------------------------------------------------------------------------------

inline constexpr const char *kTextStopped = "Veyra stopped";
inline constexpr const char *kTextDifferentGpu = "Veyra is using a different graphics card than CertiFried Studio";
inline constexpr const char *kTextInstall = "Install Veyra to use this";
inline constexpr const char *kTextStarting = "Veyra is starting…";
inline constexpr const char *kTextRunningElsewhere = "Veyra is running (used by another source).";
inline constexpr const char *kTextNotAvailable = "Not available on this PC";
inline constexpr const char *kTextAtLimit = "Your PC is already at its limit; Veyra may cause dropped frames";
inline constexpr const char *kTextUnknownHeader =
	"This Veyra build does not match CertiFried Studio. Update CertiFried Studio.";
inline constexpr const char *kTextNoExe = "Veyra is missing from this CertiFried Studio install. Reinstall CertiFried Studio.";
inline constexpr const char *kTextNeedsD3D11 = "Veyra needs CertiFried Studio to render with Direct3D 11.";
inline constexpr const char *kTextUnsupportedGpu = "Veyra has no enhancement for this graphics card";
inline constexpr const char *kTextResting =
	"Veyra is resting. It starts again when you go live, record, use the virtual camera or open the app's window.";

enum class GpuVendorId { Unknown, Nvidia, Amd, Intel };
// PCI vendor id (DXGI_ADAPTER_DESC::VendorId) -> vendor.
GpuVendorId vendorFromPciId(uint32_t vendorId);

// The exe adds " (not in the Veyra install: NVIDIA, AMD, Intel runtimes)" to a failure whenever any runtime family is
// missing from the install, even families this graphics card never uses (Task 5.3c, minor M-2). This keeps the note
// only when the GPU's own family is missing, in plain words, and drops it otherwise.
std::string wordRuntimeNote(std::string_view text, GpuVendorId vendor);

// What the bridge says about Veyra (certifried_veyra_ensure / certifried_veyra_info; control-rules.hpp).
// ReadyElsewhere (final review m7): the bridge says Veyra runs, but this answer carries no connection (the info proc
// never hands out the port and token; only ensure, from a shown source, does): Veyra runs for another source.
enum class ChildState { Unknown, NoBridge, NoExe, NoInstall, Off, Starting, Ready, Failed, ReadyElsewhere };

struct StatusInputs {
	bool needsD3D11 = false;      // OBS does not render with Direct3D 11
	bool resting = false;         // nobody sees the picture, so the source lets Veyra rest (rest-gate.hpp)
	bool adapterMismatch = false; // checkHeader() said AdapterMismatch
	bool unknownHeader = false;   // checkHeader() said Unknown
	bool headerLive = false;      // a header whose producer runs
	bool producerGone = false;    // checkHeader() said ProducerGone
	std::string headerText;       // its statusText (safeStatusText)
	ChildState child = ChildState::Unknown;
	std::string childText; // the bridge's text for Failed (plain words, no secrets)
	GpuVendorId vendor = GpuVendorId::Unknown;
};

// Whether a verdict is a live header: its producer runs and its status text is current (NoObjects, Ready). The frame
// reader follows such a header's status; the status frame shows its text.
bool verdictLive(HeaderVerdict v);
// The header's part of the status frame's inputs from one reader step (frame-reader.hpp ReaderStep: its verdict, live
// and statusText); veyra-source.cpp render() fills the rest.
void setHeaderInputs(StatusInputs &in, HeaderVerdict verdict, bool live, std::string headerText);

// The text on the dark status frame; never empty.
std::string statusFrameText(const StatusInputs &in);

} // namespace cf::veyra
