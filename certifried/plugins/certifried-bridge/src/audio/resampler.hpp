#pragma once

// Voice commands' microphone format (Task 2.9): OBS's float audio at its own rate (44.1 or 48 kHz, 1-8 channels) to
// 16 kHz mono PCM16 in frames of exactly 512 samples, as Electron Studio's audio worklet made them
// (desktop/studio/src/renderer/voice-worklet.js: an AudioContext at 16 kHz, then 512-sample Int16 chunks and an RMS
// level). studio-engine accepts only that frame (engine/frame.hpp kPcmSamples).
//
//   - Mono is taken as it is; with 2 or more channels the mono mix is 0.5 * (FL + FR), the front pair only. OBS's mix
//     may be 5.1 or 7.1 while the mic is stereo or mono: libobs then fills only FL/FR for it
//     (libobs/media-io/audio-resampler-ffmpeg.c), so a mean over all channels would make it 9.5-12 dB quieter.
//   - The rate is changed with a Kaiser-windowed sinc low-pass (cut-off 0.475 x the lower rate, about 80 dB stop band
//     at 0.5 x 16 kHz + 1 kHz and beyond), evaluated at the exact rational output positions (no drift).
//   - Each output frame is converted by toPcm16 (the worklet's formula).
//
// No libobs, no Windows: unit tested in tests/resampler-test.cpp. Not thread-safe: one thread pushes and pops.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cf {

// voice-worklet.js's conversion of n samples: s = clamp(x, -1, 1); out = s < 0 ? s * 0x8000 : s * 0x7fff, truncated
// toward zero (as an Int16Array stores it). Returns the level sqrt(sum(s * s) / n). A NaN sample counts as 0.
float toPcm16(const float *in, std::int16_t *out, std::size_t n);

class Resampler {
public:
	static constexpr int kOutRate = 16000;
	static constexpr std::size_t kFrameSamples = 512;

	// inRate 8000-192000 and channels 1-8; other values are clamped into that range.
	Resampler(int inRate, int channels);

	int inRate() const { return inRate_; }
	int channels() const { return channels_; }

	// Planar float input: planes[0 .. channels-1], each `frames` samples long (OBS's audio_data). Only planes 0 and 1
	// are read (see above).
	void push(const float *const *planes, std::size_t frames);
	// Interleaved float input: frames * channels samples.
	void pushInterleaved(const float *samples, std::size_t frames);

	// One frame of exactly kFrameSamples samples, and its level (toPcm16), when one is ready.
	bool pop(std::int16_t *out, float &level);
	// Whole frames ready to pop.
	std::size_t ready() const { return (out_.size() - outPos_) / kFrameSamples; }

	// Forgets all input and output (a new source).
	void reset();

	// The filter's half width, in input samples (the delay the output has).
	int halfWidth() const { return half_; }

private:
	void produce();

	int inRate_;
	int channels_;
	int half_ = 0;             // W: taps reach W-1 samples back and W samples ahead of the output position
	int phases_ = 256;         // kernel table rows per input sample
	std::vector<float> table_; // (phases_ + 1) rows of 2W taps

	std::vector<float> in_;  // mono input still within reach of the filter
	std::uint64_t pos_ = 0;  // the next output's position in in_, times kOutRate (exact)
	std::vector<float> out_; // 16 kHz mono floats not yet popped, from outPos_
	std::size_t outPos_ = 0;
};

} // namespace cf
