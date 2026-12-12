#include "audio/resampler.hpp"

#include <algorithm>
#include <cmath>

namespace cf {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kStopDb = 80.0; // stop-band attenuation the Kaiser window is designed for

// The zeroth-order modified Bessel function of the first kind (Kaiser window), by its power series.
double besselI0(double x)
{
	double sum = 1.0;
	double term = 1.0;
	const double q = x * x / 4.0;
	for (int k = 1; k < 64; ++k) {
		term *= q / ((double)k * (double)k);
		sum += term;
		if (term < sum * 1e-17) {
			break;
		}
	}
	return sum;
}

} // namespace

float toPcm16(const float *in, std::int16_t *out, std::size_t n)
{
	double sum = 0.0;
	for (std::size_t i = 0; i < n; ++i) {
		float s = in[i];
		if (std::isnan(s)) {
			s = 0.0f;
		}
		s = std::max(-1.0f, std::min(1.0f, s));
		sum += (double)s * (double)s;
		out[i] = (std::int16_t)(s < 0 ? s * 32768.0f : s * 32767.0f); // truncated toward zero
	}
	return n ? (float)std::sqrt(sum / (double)n) : 0.0f;
}

Resampler::Resampler(int inRate, int channels)
	: inRate_(std::max(8000, std::min(192000, inRate))),
	  channels_(std::max(1, std::min(8, channels)))
{
	// The low-pass sits below the lower of the two Nyquist frequencies: cut-off 0.475 x the lower rate (7.6 kHz for
	// 16 kHz out), transition band 0.125 x the lower rate wide (2 kHz), so the stop band starts at 0.5375 x (8.6 kHz).
	const double lower = std::min(inRate_, kOutRate);
	const double cutoff = 0.475 * lower / inRate_; // cycles per input sample
	const double width = 0.125 * lower / inRate_;  // cycles per input sample
	const double beta = 0.1102 * (kStopDb - 8.7);  // Kaiser's formula for >= 50 dB
	const double order = (kStopDb - 8.0) / (2.285 * 2.0 * kPi * width);
	half_ = (int)std::ceil(order / 2.0) + 1;

	const int taps = 2 * half_;
	table_.assign((std::size_t)(phases_ + 1) * taps, 0.0f);
	const double i0beta = besselI0(beta);
	for (int p = 0; p <= phases_; ++p) {
		const double frac = (double)p / phases_;
		float *row = &table_[(std::size_t)p * taps];
		double sum = 0.0;
		for (int j = 0; j < taps; ++j) {
			const double x = (double)(j - half_ + 1) - frac; // input sample offset from the output position
			const double r = x / half_;
			double h = 0.0;
			if (r > -1.0 && r < 1.0) {
				const double u = 2.0 * cutoff * x;
				const double sinc = u == 0.0 ? 1.0 : std::sin(kPi * u) / (kPi * u);
				h = 2.0 * cutoff * sinc * besselI0(beta * std::sqrt(1.0 - r * r)) / i0beta;
			}
			row[j] = (float)h;
			sum += h;
		}
		// Unity gain at DC for every phase.
		for (int j = 0; j < taps; ++j) {
			row[j] = (float)(row[j] / sum);
		}
	}
	reset();
}

void Resampler::reset()
{
	// W zeros of history, so the first output (at input sample W) has a full window behind it.
	in_.assign((std::size_t)half_, 0.0f);
	pos_ = (std::uint64_t)half_ * kOutRate;
	out_.clear();
	outPos_ = 0;
}

void Resampler::push(const float *const *planes, std::size_t frames)
{
	if (!planes) {
		return;
	}
	in_.reserve(in_.size() + frames);
	const float scale = 1.0f / (float)channels_;
	for (std::size_t i = 0; i < frames; ++i) {
		float sum = 0.0f;
		for (int c = 0; c < channels_; ++c) {
			sum += planes[c] ? planes[c][i] : 0.0f;
		}
		in_.push_back(sum * scale);
	}
	produce();
}

void Resampler::pushInterleaved(const float *samples, std::size_t frames)
{
	if (!samples) {
		return;
	}
	in_.reserve(in_.size() + frames);
	const float scale = 1.0f / (float)channels_;
	for (std::size_t i = 0; i < frames; ++i) {
		float sum = 0.0f;
		for (int c = 0; c < channels_; ++c) {
			sum += samples[i * channels_ + c];
		}
		in_.push_back(sum * scale);
	}
	produce();
}

void Resampler::produce()
{
	const int taps = 2 * half_;
	const std::uint64_t den = kOutRate;
	// Output n sits at input position pos_ / kOutRate; it needs input up to floor(pos) + W.
	for (;;) {
		const std::uint64_t base = pos_ / den;
		if (base + (std::uint64_t)half_ >= in_.size()) {
			break;
		}
		const std::uint64_t rem = pos_ % den;
		const double phase = (double)rem * phases_ / (double)den;
		const int p = std::min((int)phase, phases_ - 1);
		const float a = (float)(phase - p);
		const float *r0 = &table_[(std::size_t)p * taps];
		const float *r1 = r0 + taps;
		const float *x = &in_[base - (std::uint64_t)half_ + 1];
		float acc = 0.0f;
		for (int j = 0; j < taps; ++j) {
			acc += x[j] * (r0[j] + a * (r1[j] - r0[j]));
		}
		out_.push_back(acc);
		pos_ += (std::uint64_t)inRate_;
	}

	// Drop input no later output can reach (keeps in_ small; positions move with it).
	const std::uint64_t keepFrom = pos_ / den - (std::uint64_t)half_ + 1;
	if (keepFrom >= 4096) {
		in_.erase(in_.begin(), in_.begin() + (std::ptrdiff_t)keepFrom);
		pos_ -= keepFrom * den;
	}
	// And output already popped.
	if (outPos_ >= 4096) {
		out_.erase(out_.begin(), out_.begin() + (std::ptrdiff_t)outPos_);
		outPos_ = 0;
	}
}

bool Resampler::pop(std::int16_t *out, float &level)
{
	if (out_.size() - outPos_ < kFrameSamples) {
		return false;
	}
	level = toPcm16(&out_[outPos_], out, kFrameSamples);
	outPos_ += kFrameSamples;
	return true;
}

} // namespace cf
