// certifried-wake.exe's mic rules (wake-to-open Task 5, src/capture-rules.hpp): which device to open after a failure
// and how long to wait first. No mic, no clock.

#include "capture-rules.hpp"

#include "check.hpp"

#include <cstdint>
#include <cstdio>
#include <initializer_list>

using namespace cfwake;

namespace {

const CaptureRun kNoAudio{}; // an open that failed, or a capture that delivered nothing

CaptureRun audioFor(std::int64_t ms)
{
	return CaptureRun{1000, 1000 + ms};
}

bool is(const CaptureRetry &r, CaptureDevice device, std::int64_t delayMs)
{
	if (r.device != device || r.delayMs != delayMs) {
		std::fprintf(stderr, "  got %s after %lld ms, expected %s after %lld ms\n",
			     r.device == CaptureDevice::Chosen ? "chosen" : "default", (long long)r.delayMs,
			     device == CaptureDevice::Chosen ? "chosen" : "default", (long long)delayMs);
		return false;
	}
	return true;
}

// The plan's case: the chosen endpoint is lost (Voicemeeter restarting, a USB mic unplugged).
void capture_lost_falls_back()
{
	CaptureRules r(false);
	CHECK(r.current() == CaptureDevice::Chosen);
	CHECK(!r.fallenBack());
	CHECK(!r.probeChosen());
	// The same endpoint at 1 s and 2 s...
	CHECK(is(r.onFailure(CaptureFault::Failed, kNoAudio), CaptureDevice::Chosen, 1000)); // invalidated
	CHECK(r.current() == CaptureDevice::Chosen);
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Chosen, 2000)); // gone
	// ...then the default device...
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 1000));
	CHECK(r.current() == CaptureDevice::Default);
	CHECK(r.fallenBack());
	CHECK(r.probeChosen()); // it went missing: look for it
	// ...then back off, capped at 30 s (the default fails too: no mic at all).
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 2000));
	CHECK(is(r.onFailure(CaptureFault::Failed, kNoAudio), CaptureDevice::Default, 4000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 8000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 16000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 30000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 30000));
	for (int i = 0; i < 1000; ++i) {
		CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 30000)); // no overflow
	}
	CHECK(r.probeChosen()); // the default's failures do not change what is known of the chosen endpoint

	// The chosen endpoint is back: it is opened next, not looked for again, and the backoff is kept.
	r.onChosenBack();
	CHECK(r.current() == CaptureDevice::Chosen);
	CHECK(!r.fallenBack());
	CHECK(!r.probeChosen());
	// It drops at once again (missing): the default after 30 s, not a fresh 1 s / 2 s run.
	CHECK(is(r.onFailure(CaptureFault::Missing, audioFor(500)), CaptureDevice::Default, 30000));
	CHECK(r.probeChosen());
	// Back again, and this time it captures for an hour before it goes: start over at 1 s.
	r.onChosenBack();
	CHECK(is(r.onFailure(CaptureFault::Missing, audioFor(60 * 60 * 1000)), CaptureDevice::Chosen, 1000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Chosen, 2000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 1000));
}

// Review fix 1: the chosen endpoint is there (active) but will not open: Windows' microphone privacy setting refuses
// every device, or another program holds it exclusively. Looking for it must never undo the backoff.
void present_but_unopenable_backs_off()
{
	// Everything refuses (privacy off). The chosen one is "there" at every look.
	CaptureRules r(false);
	std::int64_t total = 0, last = 0;
	bool grew = true;
	for (int i = 0; i < 60; ++i) {
		if (r.probeChosen()) {
			r.onChosenBack(); // capture.cpp: the chosen endpoint is active again
		}
		const CaptureRetry next = r.onFailure(CaptureFault::Failed, kNoAudio);
		CHECK(next.delayMs >= kRetryMinMs);
		if (i >= 3 && next.delayMs < last) {
			grew = false;
		}
		last = next.delayMs;
		total += next.delayMs;
	}
	CHECK(grew);
	CHECK(last == kRetryMaxMs);
	CHECK(total > 25 * 60 * 1000); // 60 tries take over 25 minutes, not ~80 s
	CHECK(!r.probeChosen());       // it was never missing: nothing to look for

	// It went missing first (unplugged), came back but refuses to open, and the default refuses too.
	CaptureRules m(false);
	m.onFailure(CaptureFault::Missing, kNoAudio);
	m.onFailure(CaptureFault::Missing, kNoAudio);
	CHECK(is(m.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 1000));
	CHECK(is(m.onFailure(CaptureFault::Failed, kNoAudio), CaptureDevice::Default, 2000));
	CHECK(m.probeChosen());
	m.onChosenBack();
	CHECK(is(m.onFailure(CaptureFault::Failed, kNoAudio), CaptureDevice::Default, 4000)); // not chosen at 1 s
	CHECK(!m.probeChosen()); // there but refusing: not looked for again
	last = 4000;
	for (int i = 0; i < 20; ++i) {
		if (m.probeChosen()) {
			m.onChosenBack();
		}
		const CaptureRetry next = m.onFailure(CaptureFault::Failed, kNoAudio);
		CHECK(next.delayMs >= last);
		last = next.delayMs;
	}
	CHECK(last == kRetryMaxMs);
}

// The milder case: the chosen endpoint is held exclusively, the default works. The working default is kept (nothing
// to look for, so capture.cpp never drops it for the chosen one).
void held_chosen_keeps_working_default()
{
	CaptureRules r(false);
	r.onFailure(CaptureFault::Failed, kNoAudio);
	r.onFailure(CaptureFault::Failed, kNoAudio);
	CHECK(is(r.onFailure(CaptureFault::Failed, kNoAudio), CaptureDevice::Default, 1000));
	CHECK(r.fallenBack());
	CHECK(!r.probeChosen());
}

// wake.json says "default": nothing to fall back from, just the backoff.
void default_backs_off()
{
	CaptureRules r(true);
	CHECK(r.current() == CaptureDevice::Default);
	CHECK(!r.fallenBack());
	CHECK(!r.probeChosen());
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 1000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 2000));
	CHECK(is(r.onFailure(CaptureFault::Failed, kNoAudio), CaptureDevice::Default, 4000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 8000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 16000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 30000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 30000));
	CHECK(!r.fallenBack()); // the default is what was chosen
	CHECK(!r.probeChosen());
	r.onChosenBack(); // meaningless here, harmless
	CHECK(r.current() == CaptureDevice::Default);
}

// Healthy means audio delivered for kHealthyCaptureMs; that starts the sequence over. Time open with no audio does not
// count (review fix 3: a silent endpoint ends by the 15 s no-audio timeout and must keep backing off).
void healthy_capture_starts_over()
{
	CHECK(CaptureRules::audioMs(kNoAudio) == 0);
	CHECK(CaptureRules::audioMs(CaptureRun{5000, 5000}) == 0); // opened at 5 s, never delivered
	CHECK(CaptureRules::audioMs(CaptureRun{5000, 4000}) == 0); // never negative
	CHECK(CaptureRules::audioMs(audioFor(12345)) == 12345);

	CaptureRules r(false);
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Chosen, 1000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Chosen, 2000));
	CHECK(is(r.onFailure(CaptureFault::Missing, kNoAudio), CaptureDevice::Default, 1000));
	// The default captured for an hour, then it went too: try the chosen endpoint first again.
	CHECK(is(r.onFailure(CaptureFault::Failed, audioFor(60 * 60 * 1000)), CaptureDevice::Chosen, 1000));
	CHECK(!r.fallenBack());
	CHECK(is(r.onFailure(CaptureFault::Failed, audioFor(kHealthyCaptureMs - 1)), CaptureDevice::Chosen, 2000));
	CHECK(is(r.onFailure(CaptureFault::Failed, audioFor(kHealthyCaptureMs)), CaptureDevice::Chosen, 1000));

	// A silent endpoint: it opens, delivers nothing, and the 15 s no-audio timeout ends it (open 16 s, audio 0 s),
	// again and again. The waits grow to 30 s instead of starting over every time.
	CaptureRules silent(true);
	std::int64_t last = 0;
	for (int i = 0; i < 8; ++i) {
		const std::int64_t opened = i * 100000;
		const CaptureRetry next = silent.onFailure(CaptureFault::Failed, CaptureRun{opened, opened});
		CHECK(next.delayMs >= last);
		last = next.delayMs;
	}
	CHECK(last == kRetryMaxMs);

	// Opens, then drops within half a second, again and again: the waits still grow.
	CaptureRules flaky(true);
	last = 0;
	for (int i = 0; i < 8; ++i) {
		const CaptureRetry next = flaky.onFailure(CaptureFault::Failed, audioFor(500));
		CHECK(next.delayMs >= last);
		last = next.delayMs;
	}
	CHECK(last == kRetryMaxMs);
}

// Whatever happens, never faster than 1 s and never longer than 30 s.
void never_faster_than_1s()
{
	for (bool chosenIsDefault : {false, true}) {
		CaptureRules r(chosenIsDefault);
		for (int i = 0; i < 500; ++i) {
			const CaptureRun run = (i % 7 == 0) ? audioFor(kHealthyCaptureMs) : audioFor((i % 3) * 1000);
			if (i % 11 == 0 || r.probeChosen()) {
				r.onChosenBack();
			}
			const CaptureRetry next =
				r.onFailure(i % 2 == 0 ? CaptureFault::Missing : CaptureFault::Failed, run);
			CHECK(next.delayMs >= kRetryMinMs);
			CHECK(next.delayMs <= kRetryMaxMs);
			CHECK(next.device == r.current());
			if (chosenIsDefault) {
				CHECK(next.device == CaptureDevice::Default);
			}
		}
	}
	CHECK(kRetryMinMs == 1000);
	CHECK(kRetryMaxMs == 30000);
}

// Final review, Important 1: "communications" (OBS's "Default" mic) opens and follows Windows' default communications
// device; "default" keeps meaning the default recording device; anything else is an endpoint id.
void endpoint_choice()
{
	const EndpointChoice comms = endpointChoice("communications");
	CHECK(!comms.named);
	CHECK(comms.role == DefaultRole::Communications);
	for (const char *id : {"default", ""}) {
		const EndpointChoice c = endpointChoice(id);
		CHECK(!c.named);
		CHECK(c.role == DefaultRole::Console);
	}
	const EndpointChoice named = endpointChoice("{0.0.1.00000000}.{6f0c8b1e-0000-4000-8000-000000000001}");
	CHECK(named.named);
	CHECK(named.role == DefaultRole::Console); // the default that stands in for a named endpoint
	// Exact words only: anything else is taken as an endpoint id.
	CHECK(endpointChoice("Communications").named);
	CHECK(endpointChoice("Default").named);
}

} // namespace

int main()
{
	std::printf("capture_lost_falls_back\n");
	capture_lost_falls_back();
	std::printf("present_but_unopenable_backs_off\n");
	present_but_unopenable_backs_off();
	std::printf("held_chosen_keeps_working_default\n");
	held_chosen_keeps_working_default();
	std::printf("default_backs_off\n");
	default_backs_off();
	std::printf("healthy_capture_starts_over\n");
	healthy_capture_starts_over();
	std::printf("never_faster_than_1s\n");
	never_faster_than_1s();
	std::printf("endpoint_choice\n");
	endpoint_choice();
	return CHECK_RESULT();
}
