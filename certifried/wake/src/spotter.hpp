#pragma once

// certifried-wake.exe's keyword spotter: sherpa-onnx's C API (SherpaOnnxCreateKeywordSpotter) over the pinned
// zipformer GigaSpeech KWS model (certifried/wake/sherpa-pin.json), one CPU thread. The keywords are buildKeywords'
// text (wake-core.hpp), given as keywords_buf. One stream; not thread-safe (the capture thread, or --file, owns it).

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

struct SherpaOnnxKeywordSpotter;
struct SherpaOnnxOnlineStream;

namespace cfwake {

// The files the listener needs in its model folder (<exe dir>\wake-model, Task 6b's layout).
inline constexpr const wchar_t *kModelEncoder = L"encoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx";
inline constexpr const wchar_t *kModelDecoder = L"decoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx";
inline constexpr const wchar_t *kModelJoiner = L"joiner-epoch-12-avg-2-chunk-16-left-64.int8.onnx";
inline constexpr const wchar_t *kModelTokens = L"tokens.txt";
inline constexpr const wchar_t *kModelBpeVocab = L"bpe.vocab";

// The model's sample rate: the capture asks Windows for this, mono, 32-bit float.
inline constexpr int kSpotterSampleRate = 16000;

struct SpotterConfig {
	std::filesystem::path modelDir;
	std::string keywords; // buildKeywords(...).text, not empty
	float threshold = 0.25f;
	float score = 1.0f;
};

class Spotter {
public:
	// nullptr on failure, with what went wrong (no audio, no words) in *error.
	static std::unique_ptr<Spotter> create(const SpotterConfig &config, std::string *error);
	~Spotter();
	Spotter(const Spotter &) = delete;
	Spotter &operator=(const Spotter &) = delete;

	// Mono samples in [-1, 1] at `sampleRate` (sherpa-onnx resamples other rates to 16 kHz). Appends the alias of
	// each keyword heard ("computer_open_the_studio") to *hits; the stream starts afresh after each. One stream takes
	// one rate: samples at a rate other than the first call's are dropped (sherpa-onnx would end the process).
	void accept(int sampleRate, const float *samples, std::size_t count, std::vector<std::string> *hits);

	// End of input (--file): a little silence so a phrase at the very end is finished, then what is left.
	void finish(std::vector<std::string> *hits);

private:
	Spotter() = default;
	void decode(std::vector<std::string> *hits);

	const SherpaOnnxKeywordSpotter *spotter_ = nullptr;
	const SherpaOnnxOnlineStream *stream_ = nullptr;
	int rate_ = 0; // the sample rate of the first accept()
};

// True when every file the spotter needs is in `modelDir`; otherwise false, with the first missing one in *missing.
bool modelFilesPresent(const std::filesystem::path &modelDir, std::filesystem::path *missing);

// A 16-bit PCM WAV file (any sample rate; of several channels, the first), read with sherpa-onnx's own reader, as
// samples in [-1, 1]. False with what went wrong in *error.
bool readWav(const std::filesystem::path &file, std::vector<float> *samples, int *sampleRate, std::string *error);

} // namespace cfwake
