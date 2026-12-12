#include "check.hpp"
#include "audio/resampler.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using cf::Resampler;

namespace {

constexpr double kPi = 3.14159265358979323846;

// `seconds` of a sine at `hz`, amplitude `amp`, sampled at `rate`; `channels` planes (each the same signal).
std::vector<std::vector<float>> sine(int rate, int channels, double hz, double amp, double seconds)
{
	const std::size_t n = (std::size_t)(rate * seconds);
	std::vector<std::vector<float>> planes(channels, std::vector<float>(n));
	for (std::size_t i = 0; i < n; ++i) {
		const float v = (float)(amp * std::sin(2.0 * kPi * hz * (double)i / rate));
		for (int c = 0; c < channels; ++c) {
			planes[c][i] = v;
		}
	}
	return planes;
}

// Pushes `planes` in chunks of the sizes in `chunks` (repeated), then pops every whole frame. Every popped frame is
// exactly Resampler::kFrameSamples long by the API; `levels` gets each frame's level.
std::vector<std::int16_t> run(Resampler &r, const std::vector<std::vector<float>> &planes,
			      const std::vector<std::size_t> &chunks, std::vector<float> *levels = nullptr)
{
	std::vector<std::int16_t> out;
	const std::size_t n = planes[0].size();
	std::size_t at = 0;
	std::size_t k = 0;
	std::vector<const float *> ptrs(planes.size());
	while (at < n) {
		const std::size_t len = std::min(chunks[k++ % chunks.size()], n - at);
		for (std::size_t c = 0; c < planes.size(); ++c) {
			ptrs[c] = planes[c].data() + at;
		}
		r.push(ptrs.data(), len);
		at += len;
		std::int16_t frame[Resampler::kFrameSamples];
		float level = -1.0f;
		while (r.pop(frame, level)) {
			out.insert(out.end(), frame, frame + Resampler::kFrameSamples);
			if (levels) {
				levels->push_back(level);
			}
		}
	}
	return out;
}

// RMS of out[from ..] in [-1, 1] units.
double rms(const std::vector<std::int16_t> &out, std::size_t from)
{
	double sum = 0.0;
	std::size_t n = 0;
	for (std::size_t i = from; i < out.size(); ++i) {
		const double s = out[i] / 32768.0;
		sum += s * s;
		++n;
	}
	return n ? std::sqrt(sum / (double)n) : 0.0;
}

double db(double ratio)
{
	return 20.0 * std::log10(ratio);
}

// The amplitude of the `hz` component of out[from ..] at 16 kHz (Goertzel), in [-1, 1] units.
double toneAmp(const std::vector<std::int16_t> &out, std::size_t from, double hz)
{
	const double w = 2.0 * kPi * hz / Resampler::kOutRate;
	const double coeff = 2.0 * std::cos(w);
	double s1 = 0.0, s2 = 0.0;
	std::size_t n = 0;
	for (std::size_t i = from; i < out.size(); ++i) {
		const double s0 = out[i] / 32768.0 + coeff * s1 - s2;
		s2 = s1;
		s1 = s0;
		++n;
	}
	const double power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
	return n ? 2.0 * std::sqrt(std::max(0.0, power)) / (double)n : 0.0;
}

} // namespace

int main()
{
	const double amp = 0.5;
	const double inRms = amp / std::sqrt(2.0);

	// 48 kHz stereo, 1 kHz sine: 1 kHz is kept within +-1 dB (RMS and the 1 kHz component).
	{
		Resampler r(48000, 2);
		const auto out = run(r, sine(48000, 2, 1000.0, amp, 2.0), {480});
		CHECK(out.size() >= 31000 && out.size() <= 32000); // about 2 s at 16 kHz, whole frames only
		CHECK(out.size() % Resampler::kFrameSamples == 0);
		const double gain = db(rms(out, 2048) / inRms);
		std::printf("48k 1 kHz: %.3f dB\n", gain);
		CHECK(gain > -1.0 && gain < 1.0);
		const double tone = db(toneAmp(out, 2048, 1000.0) / amp);
		std::printf("48k 1 kHz component: %.3f dB\n", tone);
		CHECK(tone > -1.0 && tone < 1.0);
	}

	// The speech band is kept: 4 kHz within +-1 dB too.
	{
		Resampler r(48000, 2);
		const auto out = run(r, sine(48000, 2, 4000.0, amp, 1.0), {480});
		const double gain = db(rms(out, 2048) / inRms);
		std::printf("48k 4 kHz: %.3f dB\n", gain);
		CHECK(gain > -1.0 && gain < 1.0);
	}

	// 48 kHz stereo, 9 kHz sine (above 16 kHz's 8 kHz Nyquist): attenuated by at least 40 dB, no 7 kHz alias.
	{
		Resampler r(48000, 2);
		const auto out = run(r, sine(48000, 2, 9000.0, amp, 2.0), {480});
		const double att = db(std::max(rms(out, 2048), 1e-9) / inRms);
		std::printf("48k 9 kHz: %.3f dB\n", att);
		CHECK(att <= -40.0);
		CHECK(db(std::max(toneAmp(out, 2048, 7000.0), 1e-9) / amp) <= -40.0);
	}

	// 44.1 kHz works: 1 kHz kept within +-1 dB, 9 kHz attenuated by at least 40 dB, the right number of samples.
	{
		Resampler r(44100, 2);
		const auto out = run(r, sine(44100, 2, 1000.0, amp, 2.0), {441});
		const double expected = 2.0 * 16000.0;
		CHECK(std::fabs((double)out.size() - expected) < 2.0 * Resampler::kFrameSamples);
		const double gain = db(rms(out, 2048) / inRms);
		std::printf("44.1k 1 kHz: %.3f dB\n", gain);
		CHECK(gain > -1.0 && gain < 1.0);

		Resampler r9(44100, 1);
		const auto out9 = run(r9, sine(44100, 1, 9000.0, amp, 2.0), {441});
		const double att = db(std::max(rms(out9, 2048), 1e-9) / inRms);
		std::printf("44.1k 9 kHz: %.3f dB\n", att);
		CHECK(att <= -40.0);
	}

	// Output frames are exactly 512 samples across arbitrary input chunk sizes, and the samples do not depend on how
	// the input was cut.
	{
		const auto in = sine(48000, 2, 440.0, 0.3, 1.0);
		Resampler whole(48000, 2);
		const auto ref = run(whole, in, {in[0].size()});
		CHECK(ref.size() % Resampler::kFrameSamples == 0);
		CHECK(ref.size() >= 15 * Resampler::kFrameSamples);

		for (const std::vector<std::size_t> &chunks :
		     {std::vector<std::size_t>{1}, std::vector<std::size_t>{7, 1, 480, 3, 1024, 13},
		      std::vector<std::size_t>{511}, std::vector<std::size_t>{513, 2},
		      std::vector<std::size_t>{4800}}) {
			Resampler r(48000, 2);
			std::vector<float> levels;
			const auto out = run(r, in, chunks, &levels);
			CHECK(out == ref);
			CHECK(levels.size() * Resampler::kFrameSamples == out.size());
		}

		// Interleaved input gives the same as planar.
		std::vector<float> inter(in[0].size() * 2);
		for (std::size_t i = 0; i < in[0].size(); ++i) {
			inter[2 * i] = in[0][i];
			inter[2 * i + 1] = in[1][i];
		}
		Resampler ri(48000, 2);
		std::vector<std::int16_t> out;
		for (std::size_t at = 0; at < in[0].size(); at += 333) {
			ri.pushInterleaved(inter.data() + 2 * at, std::min<std::size_t>(333, in[0].size() - at));
			std::int16_t frame[Resampler::kFrameSamples];
			float level = 0;
			while (ri.pop(frame, level)) {
				out.insert(out.end(), frame, frame + Resampler::kFrameSamples);
			}
		}
		CHECK(out == ref);

		// Nothing pops before 512 samples are ready; ready() counts whole frames.
		Resampler rs(48000, 1);
		std::vector<float> tiny(1500, 0.1f);
		const float *p = tiny.data();
		rs.push(&p, tiny.size()); // 500 samples at 16 kHz, less the filter delay
		std::int16_t frame[Resampler::kFrameSamples];
		float level = 0;
		CHECK(rs.ready() == 0);
		CHECK(!rs.pop(frame, level));
		rs.push(&p, tiny.size());
		CHECK(rs.ready() == 1);
		CHECK(rs.pop(frame, level));
		CHECK(!rs.pop(frame, level));

		// reset() forgets everything.
		rs.reset();
		CHECK(rs.ready() == 0);
	}

	// A stereo mic in a 5.1 or 7.1 OBS mix: libobs fills only FL/FR for a stereo source
	// (libobs/media-io/audio-resampler-ffmpeg.c), so the mono mix is 0.5 * (FL + FR) and the other channels do not
	// count. The level and the tone equal the stereo case (a mean over 6 or 8 channels would be 9.5-12 dB quieter).
	{
		const auto stereo = sine(48000, 2, 1000.0, amp, 1.0);
		Resampler rs(48000, 2);
		std::vector<float> stereoLevels;
		const auto ref = run(rs, stereo, {480}, &stereoLevels);
		for (int channels : {6, 8}) {
			std::vector<std::vector<float>> planes(channels, std::vector<float>(stereo[0].size(), 0.0f));
			planes[0] = stereo[0];
			planes[1] = stereo[1];
			Resampler r(48000, channels);
			std::vector<float> levels;
			const auto out = run(r, planes, {480}, &levels);
			CHECK(out == ref);
			CHECK(levels == stereoLevels);
			const double gain = db(rms(out, 2048) / inRms);
			std::printf("48k %d ch (stereo mic) 1 kHz: %.3f dB\n", channels, gain);
			CHECK(gain > -1.0 && gain < 1.0);
			CHECK(db(toneAmp(out, 2048, 1000.0) / amp) > -1.0);

			// Interleaved the same.
			std::vector<float> inter(stereo[0].size() * channels, 0.0f);
			for (std::size_t i = 0; i < stereo[0].size(); ++i) {
				inter[i * channels] = stereo[0][i];
				inter[i * channels + 1] = stereo[1][i];
			}
			Resampler ri(48000, channels);
			std::vector<std::int16_t> outI;
			for (std::size_t at = 0; at < stereo[0].size(); at += 480) {
				ri.pushInterleaved(inter.data() + at * channels, 480);
				std::int16_t frame[Resampler::kFrameSamples];
				float level = 0;
				while (ri.pop(frame, level)) {
					outI.insert(outI.end(), frame, frame + Resampler::kFrameSamples);
				}
			}
			CHECK(outI == ref);
		}
	}

	// A mono mix stays as it is.
	{
		const auto mono = sine(48000, 1, 1000.0, amp, 1.0);
		Resampler r(48000, 1);
		const auto out = run(r, mono, {480});
		const double gain = db(rms(out, 2048) / inRms);
		CHECK(gain > -1.0 && gain < 1.0);
	}

	// Channels are mixed to mono as 0.5 * (FL + FR): opposite channels cancel.
	{
		auto in = sine(48000, 2, 1000.0, amp, 0.5);
		for (float &v : in[1]) {
			v = -v;
		}
		Resampler r(48000, 2);
		const auto out = run(r, in, {480});
		CHECK(!out.empty());
		CHECK(rms(out, 0) < 1e-4);
	}

	// The worklet's conversion and level.
	{
		const float in[8] = {1.0f, -1.0f, 0.5f, -0.5f, 2.0f, -3.0f, 0.0f, std::nanf("")};
		std::int16_t out[8];
		const float level = cf::toPcm16(in, out, 8);
		CHECK(out[0] == 32767);
		CHECK(out[1] == -32768);
		CHECK(out[2] == 16383); // 0.5 * 32767 = 16383.5, truncated
		CHECK(out[3] == -16384);
		CHECK(out[4] == 32767);
		CHECK(out[5] == -32768);
		CHECK(out[6] == 0);
		CHECK(out[7] == 0);
		// sum of squares 1 + 1 + .25 + .25 + 1 + 1 + 0 + 0 = 4.5 over 8
		CHECK(std::fabs(level - std::sqrt(4.5f / 8.0f)) < 1e-6f);

		std::vector<float> half(Resampler::kFrameSamples, 0.25f);
		std::vector<std::int16_t> o(Resampler::kFrameSamples);
		CHECK(std::fabs(cf::toPcm16(half.data(), o.data(), half.size()) - 0.25f) < 1e-6f);
	}

	// The level popped with a frame is that frame's toPcm16 level.
	{
		Resampler r(48000, 1);
		const auto in = sine(48000, 1, 1000.0, amp, 1.0);
		std::vector<float> levels;
		const auto out = run(r, in, {960}, &levels);
		CHECK(levels.size() > 4);
		const double frameRms = rms(std::vector<std::int16_t>(out.begin() + 4 * Resampler::kFrameSamples,
								      out.begin() + 5 * Resampler::kFrameSamples),
					    0);
		CHECK(std::fabs(levels[4] - frameRms) < 2e-4);
	}

	// Out-of-range construction is clamped, not undefined.
	{
		Resampler r(0, 0);
		CHECK(r.inRate() == 8000);
		CHECK(r.channels() == 1);
		Resampler r2(1000000, 99);
		CHECK(r2.inRate() == 192000);
		CHECK(r2.channels() == 8);
	}

	return CHECK_RESULT();
}
