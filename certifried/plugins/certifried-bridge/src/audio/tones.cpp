#include "audio/tones.hpp"

#include <algorithm>
#include <cmath>

namespace cf {

namespace {

constexpr double kPi = 3.14159265358979323846;

// audio.js PC_TONES.
const std::vector<ToneBlip> kDone = {{880, 0, 0.12}};
const std::vector<ToneBlip> kConfirm = {{660, 0, 0.12}, {660, 0.2, 0.12}};
const std::vector<ToneBlip> kRefused = {{220, 0, 0.2}};

// audio.js's gain automation for one blip, `t` seconds after its start.
double envelope(double t, double dur)
{
	if (t < 0 || t >= dur) {
		return 0;
	}
	if (t < kToneFade) {
		return kToneGain * t / kToneFade;
	}
	if (t > dur - kToneFade) {
		return kToneGain * (dur - t) / kToneFade;
	}
	return kToneGain;
}

} // namespace

bool parseToneKind(const std::string &name, ToneKind &kind)
{
	if (name == "done") {
		kind = ToneKind::Done;
	} else if (name == "confirm") {
		kind = ToneKind::Confirm;
	} else if (name == "refused") {
		kind = ToneKind::Refused;
	} else {
		return false;
	}
	return true;
}

const std::vector<ToneBlip> &toneBlips(ToneKind kind)
{
	switch (kind) {
	case ToneKind::Confirm:
		return kConfirm;
	case ToneKind::Refused:
		return kRefused;
	case ToneKind::Done:
	default:
		return kDone;
	}
}

std::vector<float> renderTone(ToneKind kind, int rate)
{
	rate = std::clamp(rate, 8000, 384000);
	const std::vector<ToneBlip> &blips = toneBlips(kind);
	double end = 0;
	for (const ToneBlip &b : blips) {
		end = std::max(end, b.at + b.dur);
	}
	std::vector<float> out((std::size_t)std::llround(end * rate), 0.0f);
	for (const ToneBlip &b : blips) {
		const std::size_t first = (std::size_t)std::llround(b.at * rate);
		const std::size_t last = std::min(out.size(), (std::size_t)std::llround((b.at + b.dur) * rate));
		for (std::size_t i = first; i < last; ++i) {
			const double t = (double)(i - first) / rate; // the oscillator starts at phase 0 with the blip
			out[i] += (float)(envelope(t, b.dur) * std::sin(2.0 * kPi * b.hz * t));
		}
	}
	return out;
}

} // namespace cf
