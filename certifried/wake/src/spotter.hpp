#pragma once

// certifried-wake.exe's keyword spotter: sherpa-onnx's C API (SherpaOnnxCreateKeywordSpotter) over the pinned
// zipformer GigaSpeech KWS model (certifried/wake/sherpa-pin.json), one CPU thread per stage. The keywords are
// buildKeywords' text and staged text (wake-core.hpp), each given as keywords_buf to its own spotter and stream (two
// stages over the same audio). Not thread-safe (the capture thread, or --file, owns it).

#include <cstddef>
#include <cstdint>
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
	std::string keywords;       // buildKeywords(...).text (the Full lines), not empty
	std::string stagedKeywords; // buildKeywords(...).staged (the Lead and Tail lines), not empty
	float threshold = 0.25f;    // sherpa-onnx's default; every keyword line carries its own "#"
	float score = 1.0f;
	std::int64_t leadWindowMs = 3000; // LeadArm's window (wake-core.hpp); the capture uses it, not the spotter
};

class Spotter {
public:
	// nullptr on failure, with what went wrong (no audio, no words) in *error.
	static std::unique_ptr<Spotter> create(const SpotterConfig &config, std::string *error);
	~Spotter();
	Spotter(const Spotter &) = delete;
	Spotter &operator=(const Spotter &) = delete;

	// Mono samples in [-1, 1] at `sampleRate` (sherpa-onnx resamples other rates to 16 kHz). Appends the alias of
	// each keyword heard ("computer_open_the_studio", "lead.computer", "tail.open_the_studio") to *hits; the stream
	// starts afresh after each. Whether a hit opens the Studio is LeadArm's decision (wake-core.hpp). One stream takes
	// one rate: samples at a rate other than the first call's are dropped (sherpa-onnx would end the process).
	void accept(int sampleRate, const float *samples, std::size_t count, std::vector<std::string> *hits);

	// End of input (--file): a little silence so a phrase at the very end is finished, then what is left.
	void finish(std::vector<std::string> *hits);

private:
	// Two-stage spotting (wake-core.hpp): stage 0 spots the Full lines, stage 1 the Lead and Tail lines, each with
	// its own sherpa-onnx spotter and stream over the same audio.
	static constexpr int kStages = 2;
	struct Stage {
		const SherpaOnnxKeywordSpotter *spotter = nullptr;
		const SherpaOnnxOnlineStream *stream = nullptr;
	};

	Spotter() = default;
	void decode(Stage &stage, std::vector<std::string> *hits);

	Stage stages_[kStages];
	int rate_ = 0; // the sample rate of the first accept()
};

// True when every file the spotter needs is in `modelDir`; otherwise false, with the first missing one in *missing.
bool modelFilesPresent(const std::filesystem::path &modelDir, std::filesystem::path *missing);

// A 16-bit PCM WAV file (any sample rate; of several channels, the first), read with sherpa-onnx's own reader, as
// samples in [-1, 1]. False with what went wrong in *error.
bool readWav(const std::filesystem::path &file, std::vector<float> *samples, int *sampleRate, std::string *error);

} // namespace cfwake
