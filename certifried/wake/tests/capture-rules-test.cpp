// certifried-wake.exe's mic rules (wake-to-open Task 5, src/capture-rules.hpp): which device to open after a failure
// and how long to wait first. No mic, no clock.

#include "capture-rules.hpp"

#include "check.hpp"

#include <cstdint>
#include <cstdio>
#include <initializer_list>

using namespace cfwake;

namespace {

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
	// The same endpoint at 1 s and 2 s...
	CHECK(is(r.onFailure(0), CaptureDevice::Chosen, 1000)); // could not be opened at all
	CHECK(r.current() == CaptureDevice::Chosen);
	CHECK(is(r.onFailure(0), CaptureDevice::Chosen, 2000));
	// ...then the default device...
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 1000));
	CHECK(r.current() == CaptureDevice::Default);
	CHECK(r.fallenBack());
	// ...then back off, capped at 30 s.
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 2000));
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 4000));
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 8000));
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 16000));
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 30000));
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 30000));
	for (int i = 0; i < 1000; ++i) {
		CHECK(is(r.onFailure(0), CaptureDevice::Default, 30000)); // no overflow, ever
	}
	CHECK(r.fallenBack());

	// The chosen endpoint is back: it is used again, and a later loss starts over at 1 s.
	r.onChosenBack();
	CHECK(r.current() == CaptureDevice::Chosen);
	CHECK(!r.fallenBack());
	CHECK(is(r.onFailure(0), CaptureDevice::Chosen, 1000));
}

// wake.json says "default": nothing to fall back from, just the backoff.
void default_backs_off()
{
	CaptureRules r(true);
	CHECK(r.current() == CaptureDevice::Default);
	CHECK(!r.fallenBack());
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 1000));
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 2000));
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 4000));
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 8000));
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 16000));
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 30000));
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 30000));
	CHECK(!r.fallenBack()); // the default is what was chosen
	r.onChosenBack();       // meaningless here, harmless
	CHECK(r.current() == CaptureDevice::Default);
}

// A device that captured for a while and then stopped starts the sequence again; one that opens and drops at once
// keeps backing off (no 1-a-second loop).
void healthy_capture_starts_over()
{
	CaptureRules r(false);
	CHECK(is(r.onFailure(0), CaptureDevice::Chosen, 1000));
	CHECK(is(r.onFailure(0), CaptureDevice::Chosen, 2000));
	CHECK(is(r.onFailure(0), CaptureDevice::Default, 1000));
	// The default captured for an hour, then it went too: try the chosen endpoint first again.
	CHECK(is(r.onFailure(60 * 60 * 1000), CaptureDevice::Chosen, 1000));
	CHECK(!r.fallenBack());
	CHECK(is(r.onFailure(kHealthyCaptureMs - 1), CaptureDevice::Chosen, 2000)); // short run: still counting
	CHECK(is(r.onFailure(kHealthyCaptureMs), CaptureDevice::Chosen, 1000));     // healthy: start over

	// Opens, then drops within a second, again and again: the waits still grow.
	CaptureRules flaky(true);
	std::int64_t last = 0;
	for (int i = 0; i < 8; ++i) {
		const CaptureRetry next = flaky.onFailure(500);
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
			const std::int64_t ran = (i % 7 == 0) ? kHealthyCaptureMs : (i % 3) * 1000;
			if (i % 11 == 0) {
				r.onChosenBack();
			}
			const CaptureRetry next = r.onFailure(ran);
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

} // namespace

int main()
{
	std::printf("capture_lost_falls_back\n");
	capture_lost_falls_back();
	std::printf("default_backs_off\n");
	default_backs_off();
	std::printf("healthy_capture_starts_over\n");
	healthy_capture_starts_over();
	std::printf("never_faster_than_1s\n");
	never_faster_than_1s();
	return CHECK_RESULT();
}
