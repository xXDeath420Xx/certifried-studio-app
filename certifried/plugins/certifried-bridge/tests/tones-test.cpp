#include "check.hpp"
#include "audio/tones.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using cf::ToneKind;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 48000;

// The amplitude of the `hz` component of samples [from, to): Goertzel, normalised so a full-length sine of amplitude A
// reads A.
double goertzel(const std::vector<float> &x, std::size_t from, std::size_t to, double hz, int rate)
{
	const double w = 2.0 * kPi * hz / rate;
	const double coeff = 2.0 * std::cos(w);
	double s1 = 0, s2 = 0;
	for (std::size_t i = from; i < to; ++i) {
		const double s0 = x[i] + coeff * s1 - s2;
		s2 = s1;
		s1 = s0;
	}
	const double power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
	return 2.0 * std::sqrt(std::max(0.0, power)) / (double)(to - from);
}

double peak(const std::vector<float> &x, std::size_t from, std::size_t to)
{
	double p = 0;
	for (std::size_t i = from; i < to; ++i) {
		p = std::max(p, (double)std::fabs(x[i]));
	}
	return p;
}

std::size_t at(double seconds)
{
	return (std::size_t)std::llround(seconds * kRate);
}

// One blip of `hz` between start and start+dur: the right frequency at the expected level, no other tone, peak 0.3,
// silent edges, the 5 ms fades.
void checkBlip(const std::vector<float> &x, double start, double dur, double hz, const char *name)
{
	const std::size_t a = at(start), b = at(start + dur);
	CHECK(b <= x.size());
	if (b > x.size()) {
		return;
	}
	// The envelope's mean over the blip is 0.3 * (1 - fade/dur): the 5 ms ramps each lose half their area.
	const double expected = 0.3 * (1.0 - 0.005 / dur);
	const double amp = goertzel(x, a, b, hz, kRate);
	std::printf("%s: %.0f Hz %.4f (want %.4f)\n", name, hz, amp, expected);
	CHECK(std::fabs(amp - expected) < 0.01);
	// Nothing at the other tones' frequencies, or at a neighbour.
	for (double other : {220.0, 660.0, 880.0, 1000.0, 440.0}) {
		if (other != hz) {
			CHECK(goertzel(x, a, b, other, kRate) < 0.02);
		}
	}
	CHECK(std::fabs(peak(x, a, b) - 0.3) < 0.001);
	// The edges are silent and the fades are linear: the first and last 5 ms stay under the ramp.
	CHECK(std::fabs(x[a]) < 1e-6);
	CHECK(peak(x, a, a + at(0.0025)) <= 0.15 + 1e-3);
	CHECK(peak(x, b - at(0.0025), b) <= 0.15 + 1e-3);
	CHECK(peak(x, a + at(0.0025), a + at(0.005)) > 0.15 - 0.02);
	// Held at 0.3 in the middle: every quarter period has a sample near the gain.
	CHECK(peak(x, a + at(dur / 2), a + at(dur / 2) + kRate / (std::size_t)hz) > 0.29);
}

} // namespace

int main()
{
	ToneKind k;
	CHECK(cf::parseToneKind("done", k) && k == ToneKind::Done);
	CHECK(cf::parseToneKind("confirm", k) && k == ToneKind::Confirm);
	CHECK(cf::parseToneKind("refused", k) && k == ToneKind::Refused);
	CHECK(!cf::parseToneKind("Done", k));
	CHECK(!cf::parseToneKind("", k));
	CHECK(!cf::parseToneKind("beep", k));

	// The table matches audio.js PC_TONES.
	CHECK(cf::toneBlips(ToneKind::Done).size() == 1);
	CHECK(cf::toneBlips(ToneKind::Done)[0].hz == 880 && cf::toneBlips(ToneKind::Done)[0].dur == 0.12);
	CHECK(cf::toneBlips(ToneKind::Confirm).size() == 2);
	CHECK(cf::toneBlips(ToneKind::Confirm)[1].at == 0.2);
	CHECK(cf::toneBlips(ToneKind::Refused)[0].hz == 220 && cf::toneBlips(ToneKind::Refused)[0].dur == 0.2);
	CHECK(cf::kToneGain == 0.3 && cf::kToneFade == 0.005);

	// done: one 880 Hz blip, 120 ms.
	const std::vector<float> done = cf::renderTone(ToneKind::Done, kRate);
	CHECK(done.size() == at(0.12));
	checkBlip(done, 0, 0.12, 880, "done");

	// confirm: 660 Hz at 0-120 ms and 200-320 ms, silence between.
	const std::vector<float> confirm = cf::renderTone(ToneKind::Confirm, kRate);
	CHECK(confirm.size() == at(0.32));
	checkBlip(confirm, 0, 0.12, 660, "confirm 1");
	checkBlip(confirm, 0.2, 0.12, 660, "confirm 2");
	CHECK(peak(confirm, at(0.12), at(0.2)) < 1e-6);

	// refused: one 220 Hz blip, 200 ms.
	const std::vector<float> refused = cf::renderTone(ToneKind::Refused, kRate);
	CHECK(refused.size() == at(0.2));
	checkBlip(refused, 0, 0.2, 220, "refused");

	// Another rate: the same lengths in time.
	CHECK(cf::renderTone(ToneKind::Done, 44100).size() == (std::size_t)std::llround(0.12 * 44100));
	CHECK(cf::renderTone(ToneKind::Confirm, 16000).size() == (std::size_t)std::llround(0.32 * 16000));
	// Out-of-range rates are clamped, never zero or huge.
	CHECK(cf::renderTone(ToneKind::Done, 0).size() == (std::size_t)std::llround(0.12 * 8000));
	CHECK(cf::renderTone(ToneKind::Done, -5).size() == (std::size_t)std::llround(0.12 * 8000));
	CHECK(cf::renderTone(ToneKind::Done, 10000000).size() == (std::size_t)std::llround(0.12 * 384000));

	return CHECK_RESULT();
}
