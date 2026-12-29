// header-check (Task 5.4): the "Veyra (enhanced capture)" source's rules on the shared header: magic, version,
// format, size and slot checks, the adapter LUID, a stale or dead producer, the 500 ms / 2 s timing, the open retry,
// the status frame's text and the runtime note's wording for the GPU in use. Task 5.5b: the fork's own header before
// its first frame (format set, size 0) and the text the source shows for it.

#include "header-check.hpp"
#include "control-rules.hpp"

#include "check.hpp"

#include <cstring>
#include <string>
#include <vector>

using namespace cf::veyra;

namespace {

HeaderSnapshot good()
{
	HeaderSnapshot h;
	h.magic = kMagic;
	h.version = kVersion;
	h.width = 2560;
	h.height = 1440;
	h.dxgiFormat = kFormatR8G8B8A8Unorm;
	h.adapter = {0x1234, 7};
	h.frameCounter = 42;
	h.latestSlot = 1;
	h.producerAlive = 4242;
	h.status = kStatusOk;
	return h;
}

const Luid kObs{0x1234, 7};

void magicAndVersion()
{
	CHECK(checkHeader(good(), kObs, true) == HeaderVerdict::Ready);
	// The fork's bytes "CFVY".
	const char bytes[4] = {'C', 'F', 'V', 'Y'};
	uint32_t m = 0;
	std::memcpy(&m, bytes, 4);
	CHECK(m == kMagic);

	HeaderSnapshot h = good();
	h.magic = 0; // the producer has not finished the header
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::NotReady);
	h.magic = kMagic ^ 1;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	h = good();
	h.version = 2;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	h.version = 0;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
}

void formatSizeSlots()
{
	HeaderSnapshot h = good();
	h.dxgiFormat = 10; // R16G16B16A16_FLOAT: never published
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	h = good();
	h.width = kMaxSide + 1;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	h = good();
	h.height = 0; // one side of the size is zero, the other is not
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	h.latestSlot = kNoSlot;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	h = good();
	h.width = 0;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	h.latestSlot = kNoSlot;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	h = good();
	h.latestSlot = 3;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	h.latestSlot = kNoSlot; // nothing to show is fine
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Ready);
	// No textures yet: width 0, no slot, no adapter.
	h = good();
	h.width = h.height = 0;
	h.dxgiFormat = 0;
	h.adapter = {};
	h.latestSlot = kNoSlot;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::NoObjects);
	// A slot published while the size says "no objects" is not a header we understand.
	h.latestSlot = 0;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
}

// The header exactly as the shipped fork's SharedTextureOutput::start() writes it (certifried-headless-f3efdc7,
// src/engine/SharedTextureOutput.cpp:257-265): width = height = 0, dxgiFormat = R8G8B8A8_UNORM ("always", its header's
// contract), a zero LUID, no slot, the producer's pid, and its status. It stays so until the first frame's objects.
HeaderSnapshot forkInitial(uint32_t status, const std::string &text)
{
	HeaderSnapshot h;
	h.magic = kMagic;
	h.version = kVersion;
	h.width = h.height = 0;
	h.dxgiFormat = kFormatR8G8B8A8Unorm;
	h.adapter = {};
	h.frameCounter = 0;
	h.latestSlot = kNoSlot;
	h.producerAlive = 4242;
	h.status = status;
	h.statusText = text;
	return h;
}

void forkInitialHeader()
{
	// Not ready yet, whether the format is already set (the fork) or still 0.
	HeaderSnapshot h = forkInitial(kStatusDeviceBusy, "busy");
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::NoObjects);
	h.dxgiFormat = 0;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::NoObjects);
	// A takeover of a dead producer's header keeps its frameCounter: still not ready.
	h = forkInitial(kStatusNoSignal, "");
	h.frameCounter = 812;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::NoObjects);
	// Its producer gone: gone, as before.
	CHECK(checkHeader(h, kObs, false) == HeaderVerdict::ProducerGone);

	// A zero size with a slot published is not a header we understand, with either format.
	h = forkInitial(kStatusOk, "");
	h.latestSlot = 0;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	h.dxgiFormat = 0;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	// One side zero, the other not: unknown, with or without a slot.
	for (const uint32_t slot : {kNoSlot, 0u}) {
		h = forkInitial(kStatusOk, "");
		h.latestSlot = slot;
		h.width = 2560;
		CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
		h.width = 0;
		h.height = 1440;
		CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	}
	// A zero size with a format the fork never writes: unknown.
	h = forkInitial(kStatusOk, "");
	h.dxgiFormat = 10;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Unknown);
	// The objects made (size, format, LUID) but nothing published yet: ready, nothing to copy.
	h = forkInitial(kStatusOk, "");
	h.width = 2560;
	h.height = 1440;
	h.adapter = kObs;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::Ready);
}

// What the source shows before its first frame: the header's own words (the headless writes /status and the header
// from the same state, apps/veyra-headless/main.cpp publish()), never "does not match". The text of one render goes
// header -> checkHeader -> setHeaderInputs -> statusFrameText, as veyra-source.cpp render() does it.
std::string shownText(const HeaderSnapshot &h, ChildState child)
{
	const HeaderVerdict v = checkHeader(h, kObs, true);
	StatusInputs in;
	setHeaderInputs(in, v, verdictLive(v), h.statusText);
	in.child = child;
	in.vendor = GpuVendorId::Nvidia;
	return statusFrameText(in);
}

void textBeforeFirstFrame()
{
	// The fork's words (apps/veyra-headless/main.cpp kBusyText and publish()).
	const std::string busy = "Veyra's window is open. Close it to use Veyra inside CertiFried Studio.";
	const std::string starting = "Veyra is starting the capture.";
	const std::string stopped = "Veyra is stopped.";
	const std::string failed = "Veyra could not start: the source did not start";

	// /status says device_busy (the owner's Veyra window holds the capture device)...
	const auto busyStatus = parseStatus(
		R"({"state":"device_busy","device":"","preset":"","fps":0,"width":0,"height":0,"statusText":")" + busy +
		R"(","errorCode":""})");
	CHECK(busyStatus && busyStatus->state == VeyraState::DeviceBusy && busyStatus->width == 0);
	// ...and the header at the same moment: the fork's initial objects with the busy status.
	for (const ChildState child : {ChildState::Ready, ChildState::Starting}) {
		CHECK(shownText(forkInitial(kStatusDeviceBusy, busy), child) == busy);
	}

	// /status says starting: the header's starting words.
	const auto startingStatus = parseStatus(
		R"({"state":"starting","device":"","preset":"","fps":0,"width":0,"height":0,"statusText":")" + starting +
		R"(","errorCode":""})");
	CHECK(startingStatus && startingStatus->state == VeyraState::Starting);
	CHECK(shownText(forkInitial(kStatusNoSignal, starting), ChildState::Ready) == starting);

	// Idle and failed before any frame: their words too.
	CHECK(shownText(forkInitial(kStatusNoSignal, stopped), ChildState::Ready) == stopped);
	CHECK(shownText(forkInitial(kStatusError, failed), ChildState::Ready) == failed);
	CHECK(shownText(forkInitial(kStatusError, "Install Veyra to use this."), ChildState::Ready) ==
	      "Install Veyra to use this.");

	// Never "does not match" for any header state the fork writes before its first frame.
	for (const uint32_t status : {kStatusOk, kStatusNoSignal, kStatusDeviceBusy, kStatusError}) {
		for (const uint32_t format : {kFormatR8G8B8A8Unorm, 0u}) {
			HeaderSnapshot h = forkInitial(status, busy);
			h.dxgiFormat = format;
			CHECK(shownText(h, ChildState::Ready) != kTextUnknownHeader);
		}
	}

	// A header we really do not understand still says so.
	HeaderSnapshot bad = forkInitial(kStatusDeviceBusy, busy);
	bad.latestSlot = 0;
	CHECK(shownText(bad, ChildState::Ready) == kTextUnknownHeader);
	bad = forkInitial(kStatusDeviceBusy, busy);
	bad.width = 2560;
	CHECK(shownText(bad, ChildState::Ready) == kTextUnknownHeader);
}

void headerInputs()
{
	// Which verdicts are a live header (its producer runs and its text is current): frame-reader uses the same rule.
	CHECK(verdictLive(HeaderVerdict::NoObjects));
	CHECK(verdictLive(HeaderVerdict::Ready));
	CHECK(!verdictLive(HeaderVerdict::NotReady));
	CHECK(!verdictLive(HeaderVerdict::Unknown));
	CHECK(!verdictLive(HeaderVerdict::ProducerGone));
	CHECK(!verdictLive(HeaderVerdict::AdapterMismatch));

	StatusInputs in;
	setHeaderInputs(in, HeaderVerdict::AdapterMismatch, false, "x");
	CHECK(in.adapterMismatch && !in.unknownHeader && !in.headerLive && !in.producerGone && in.headerText == "x");
	setHeaderInputs(in, HeaderVerdict::Unknown, false, "");
	CHECK(!in.adapterMismatch && in.unknownHeader && !in.headerLive && !in.producerGone);
	setHeaderInputs(in, HeaderVerdict::ProducerGone, false, "");
	CHECK(!in.unknownHeader && in.producerGone && !in.headerLive);
	setHeaderInputs(in, HeaderVerdict::NoObjects, true, "busy");
	CHECK(!in.unknownHeader && !in.producerGone && in.headerLive && in.headerText == "busy");
	setHeaderInputs(in, HeaderVerdict::NotReady, false, "");
	CHECK(!in.adapterMismatch && !in.unknownHeader && !in.headerLive && !in.producerGone && in.headerText.empty());
}

void adapterLuid()
{
	HeaderSnapshot h = good();
	h.adapter = {0x1235, 7};
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::AdapterMismatch);
	h.adapter = {0x1234, 8};
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::AdapterMismatch);
	// A zero LUID never mismatches (the producer writes it with its first objects).
	h.adapter = {};
	h.width = h.height = 0;
	h.dxgiFormat = 0;
	h.latestSlot = kNoSlot;
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::NoObjects);
	// A dead producer wins over a mismatch (nothing to show either way; the reason is that it stopped).
	h = good();
	h.adapter = {9, 9};
	CHECK(checkHeader(h, kObs, false) == HeaderVerdict::ProducerGone);
}

// Final review m1: a torn read (width of the new size, height still 0; or a LUID half written) alone never makes the
// source say "does not match"; the same verdict twice in a row does.
void tornRead()
{
	HeaderSnapshot torn = good();
	torn.height = 0; // one side zero: Unknown on its own
	CHECK(checkHeader(torn, kObs, true) == HeaderVerdict::Unknown);
	HeaderSnapshot otherCard = good();
	otherCard.adapter = {0x1234, 0}; // half of the LUID written
	CHECK(checkHeader(otherCard, kObs, true) == HeaderVerdict::AdapterMismatch);

	// Reads alternate between the given snapshots; `reads` counts them.
	auto alternating = [](std::vector<HeaderSnapshot> seq, int &reads) {
		return [seq, &reads]() { return seq[static_cast<size_t>(reads++) % seq.size()]; };
	};
	auto running = [](uint32_t) { return true; };
	int reads = 0;

	// Torn, then whole: NotReady for this step (no "does not match"), after exactly two reads.
	CheckedHeader c = readCheckedHeader(alternating({torn, good()}, reads), kObs, running);
	CHECK(c.verdict == HeaderVerdict::NotReady && reads == 2);
	CHECK(!verdictLive(c.verdict));
	StatusInputs in;
	setHeaderInputs(in, c.verdict, verdictLive(c.verdict), c.snapshot.statusText);
	CHECK(!in.unknownHeader && !in.adapterMismatch);
	// Width and height alternating between two different torn shapes, each Unknown: Unknown (they agree).
	HeaderSnapshot tornOther = good();
	tornOther.width = 0;
	reads = 0;
	c = readCheckedHeader(alternating({torn, tornOther}, reads), kObs, running);
	CHECK(c.verdict == HeaderVerdict::Unknown && reads == 2);
	// Whole then torn never happens within one call (a good first read needs no second), so: one read, Ready.
	reads = 0;
	c = readCheckedHeader(alternating({good(), torn}, reads), kObs, running);
	CHECK(c.verdict == HeaderVerdict::Ready && reads == 1 && c.snapshot.height == 1440);
	// A header that really is unknown or on another card: the second read agrees, and the verdict stands.
	reads = 0;
	c = readCheckedHeader(alternating({torn}, reads), kObs, running);
	CHECK(c.verdict == HeaderVerdict::Unknown && reads == 2);
	reads = 0;
	c = readCheckedHeader(alternating({otherCard}, reads), kObs, running);
	CHECK(c.verdict == HeaderVerdict::AdapterMismatch && reads == 2);
	// A half-written LUID followed by the whole one: NotReady, not AdapterMismatch.
	reads = 0;
	c = readCheckedHeader(alternating({otherCard, good()}, reads), kObs, running);
	CHECK(c.verdict == HeaderVerdict::NotReady && reads == 2);
	// Mismatch then Unknown: they disagree, so NotReady too.
	reads = 0;
	c = readCheckedHeader(alternating({otherCard, torn}, reads), kObs, running);
	CHECK(c.verdict == HeaderVerdict::NotReady);
	// Every other verdict is one read: NoObjects, ProducerGone (running asked with the header's pid), NotReady.
	HeaderSnapshot noObjects = good();
	noObjects.width = noObjects.height = 0;
	noObjects.latestSlot = kNoSlot;
	reads = 0;
	CHECK(readCheckedHeader(alternating({noObjects, torn}, reads), kObs, running).verdict == HeaderVerdict::NoObjects &&
	      reads == 1);
	uint32_t askedPid = 0;
	reads = 0;
	c = readCheckedHeader(alternating({good()}, reads), kObs, [&askedPid](uint32_t pid) {
		askedPid = pid;
		return false;
	});
	CHECK(c.verdict == HeaderVerdict::ProducerGone && reads == 1 && askedPid == 4242);
	HeaderSnapshot empty;
	reads = 0;
	CHECK(readCheckedHeader(alternating({empty}, reads), kObs, running).verdict == HeaderVerdict::NotReady &&
	      reads == 1);
	// No running callback: a producer is never taken as running.
	reads = 0;
	CHECK(readCheckedHeader(alternating({good()}, reads), kObs, nullptr).verdict == HeaderVerdict::ProducerGone);
}

void staleProducer()
{
	HeaderSnapshot h = good();
	h.producerAlive = 0; // a clean stop
	CHECK(checkHeader(h, kObs, true) == HeaderVerdict::ProducerGone);
	h.producerAlive = 4242; // a pid that no longer runs (the caller asked Windows)
	CHECK(checkHeader(h, kObs, false) == HeaderVerdict::ProducerGone);
	// The version is checked before the producer: a header we don't understand stays "unknown".
	h.version = 9;
	CHECK(checkHeader(h, kObs, false) == HeaderVerdict::Unknown);
}

void timing()
{
	FrameTimer t;
	// Nothing copied yet: the status frame at once.
	CHECK(t.display(0) == Display::Status);
	t.frameCopied(1000);
	CHECK(t.display(1000) == Display::Frame);
	CHECK(t.display(1499) == Display::Frame);
	// No fresh frame for 500 ms: the last frame.
	CHECK(t.display(1500) == Display::LastFrame);
	CHECK(t.display(3499) == Display::LastFrame);
	// 2 s after that: the status frame.
	CHECK(t.display(3500) == Display::Status);
	// A new frame brings it back.
	t.frameCopied(4000);
	CHECK(t.display(4000) == Display::Frame);

	// The producer gone: the last frame at once, the status frame 2 s later.
	t.producerLost(4100);
	CHECK(t.display(4100) == Display::LastFrame);
	CHECK(t.display(6099) == Display::LastFrame);
	CHECK(t.display(6100) == Display::Status);
	// A later loss report does not push the status frame back.
	t.producerLost(6500);
	CHECK(t.display(6500) == Display::Status);
	// The next frame clears the loss.
	t.frameCopied(7000);
	CHECK(t.display(7000) == Display::Frame);

	// reset(): back to "no frame".
	t.reset();
	CHECK(!t.haveFrame());
	CHECK(t.display(7000) == Display::Status);
	// ...and a new session opens at once, whatever was tried before.
	FrameTimer r;
	CHECK(r.shouldTryOpen(100));
	CHECK(!r.shouldTryOpen(200));
	r.reset();
	CHECK(r.shouldTryOpen(300));
}

void retry()
{
	FrameTimer t;
	CHECK(t.shouldTryOpen(0));
	CHECK(!t.shouldTryOpen(1));
	CHECK(!t.shouldTryOpen(1999));
	CHECK(t.shouldTryOpen(2000));
	CHECK(!t.shouldTryOpen(3000));
	t.opened();
	CHECK(t.shouldTryOpen(3001)); // a failure right after an open may try again at once
}

void statusText()
{
	// NUL inside the 128 bytes ends it.
	char b[128] = {};
	std::memcpy(b, "Veyra is stopped.", 17);
	CHECK(safeStatusText(b, sizeof(b)) == "Veyra is stopped.");
	// No NUL at all: 127 bytes at most.
	char full[128];
	std::memset(full, 'a', sizeof(full));
	CHECK(safeStatusText(full, sizeof(full)).size() == 127);
	// Control characters and invalid UTF-8 become '?'; valid UTF-8 stays.
	const char bad[] = "a\x01" "b\xff" "c\xe2\x80\xa6";
	CHECK(safeStatusText(bad, sizeof(bad)) == std::string("a?b?c\xe2\x80\xa6"));
	// A cut-off multi-byte sequence at the end.
	const char cut[] = {'o', 'k', '\xe2', '\x80'};
	CHECK(safeStatusText(cut, sizeof(cut)) == "ok??");
	CHECK(safeStatusText(nullptr, 0).empty());
}

void runtimeNote()
{
	const std::string msg = "Veyra could not start: the engine stopped (not in the Veyra install: NVIDIA, AMD, Intel runtimes)";
	// NVIDIA card, NVIDIA missing: kept, in plain words.
	const std::string nv = wordRuntimeNote(msg, GpuVendorId::Nvidia);
	CHECK(nv.find("not in the Veyra install") == std::string::npos);
	CHECK(nv.find("NVIDIA") != std::string::npos);
	CHECK(nv.find("AMD") == std::string::npos);
	CHECK(nv.find("Intel") == std::string::npos);
	CHECK(nv.rfind("Veyra could not start: the engine stopped", 0) == 0);
	// NVIDIA card, only AMD and Intel missing: the note goes.
	const std::string other = "Veyra could not start: x (not in the Veyra install: AMD, Intel runtimes)";
	CHECK(wordRuntimeNote(other, GpuVendorId::Nvidia) == "Veyra could not start: x");
	// AMD card, AMD missing.
	const std::string amd = wordRuntimeNote(other, GpuVendorId::Amd);
	CHECK(amd.find("AMD") != std::string::npos && amd.find("Intel") == std::string::npos);
	// Intel card.
	const std::string intel = wordRuntimeNote(other, GpuVendorId::Intel);
	CHECK(intel.find("Intel") != std::string::npos && intel.find("AMD") == std::string::npos);
	// Unknown card: the note goes.
	CHECK(wordRuntimeNote(other, GpuVendorId::Unknown) == "Veyra could not start: x");
	// No note: unchanged.
	CHECK(wordRuntimeNote("Veyra is stopped.", GpuVendorId::Nvidia) == "Veyra is stopped.");
	// Something that only looks like a note in the middle is left alone.
	const std::string mid = "a (not in the Veyra install: NVIDIA runtimes) b";
	CHECK(wordRuntimeNote(mid, GpuVendorId::Nvidia) == mid);
	CHECK(vendorFromPciId(0x10DE) == GpuVendorId::Nvidia);
	CHECK(vendorFromPciId(0x1002) == GpuVendorId::Amd);
	CHECK(vendorFromPciId(0x8086) == GpuVendorId::Intel);
	CHECK(vendorFromPciId(0x1414) == GpuVendorId::Unknown);
}

void frameText()
{
	StatusInputs in;
	CHECK(statusFrameText(in) == kTextStopped);
	in.child = ChildState::Starting;
	CHECK(statusFrameText(in) == kTextStarting);
	in.child = ChildState::NoInstall;
	CHECK(statusFrameText(in) == kTextInstall);
	in.child = ChildState::NoExe;
	CHECK(statusFrameText(in) == kTextNoExe);
	in.child = ChildState::Failed;
	in.childText = "Veyra stopped unexpectedly.";
	CHECK(statusFrameText(in) == "Veyra stopped unexpectedly.");
	in.childText.clear();
	CHECK(statusFrameText(in) == kTextStopped);

	// Ready, but the header is not open yet: starting. The producer gone while the bridge still says ready: stopped.
	in.child = ChildState::Ready;
	CHECK(statusFrameText(in) == kTextStarting);
	in.producerGone = true;
	CHECK(statusFrameText(in) == kTextStopped);
	in.child = ChildState::Starting; // the bridge restarts it
	CHECK(statusFrameText(in) == kTextStarting);
	in.producerGone = false;

	// A live header's own text wins over the bridge's state.
	in.child = ChildState::Ready;
	in.headerLive = true;
	in.headerText = "Veyra's window is open. Close it to use Veyra inside CertiFried Studio.";
	CHECK(statusFrameText(in) == in.headerText);
	in.headerText.clear();
	CHECK(statusFrameText(in) == kTextStopped);
	// ...with the runtime note worded for the GPU in use.
	in.vendor = GpuVendorId::Nvidia;
	in.headerText = "Veyra could not start: x (not in the Veyra install: AMD, Intel runtimes)";
	CHECK(statusFrameText(in) == "Veyra could not start: x");
	// The exe's own "Install Veyra to use this." is the same message.
	in.headerText = "Install Veyra to use this.";
	CHECK(statusFrameText(in) == "Install Veyra to use this.");

	// The adapter mismatch wins over everything but Direct3D 11.
	in.adapterMismatch = true;
	CHECK(statusFrameText(in) == kTextDifferentGpu);
	in.unknownHeader = true;
	CHECK(statusFrameText(in) == kTextDifferentGpu);
	in.adapterMismatch = false;
	CHECK(statusFrameText(in) == kTextUnknownHeader);
	// Resting is said before anything the stopped capture leaves behind.
	in.resting = true;
	CHECK(statusFrameText(in) == kTextResting);
	in.needsD3D11 = true;
	CHECK(statusFrameText(in) == kTextNeedsD3D11);
}

} // namespace

int main()
{
	magicAndVersion();
	formatSizeSlots();
	forkInitialHeader();
	adapterLuid();
	tornRead();
	staleProducer();
	timing();
	retry();
	statusText();
	runtimeNote();
	frameText();
	headerInputs();
	textBeforeFirstFrame();
	return CHECK_RESULT();
}
