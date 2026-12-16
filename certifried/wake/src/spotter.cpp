#include "spotter.hpp"

#include "listener-rules.hpp"
#include "wake-log.hpp"

#include <sherpa-onnx/c-api/c-api.h>

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <system_error>

namespace cfwake {

namespace fs = std::filesystem;

namespace {

constexpr std::uintmax_t kTokensMaxBytes = 1024 * 1024;
// --file reads the whole recording; an hour of 16 kHz 16-bit mono is 115 MB.
constexpr std::uintmax_t kWavMaxBytes = 1024ull * 1024 * 1024;
// Samples handed to sherpa-onnx at a time.
constexpr std::size_t kMaxChunk = std::size_t(1) << 20;

bool isAscii(const std::wstring &s)
{
	for (wchar_t c : s) {
		if (c >= 0x80) {
			return false;
		}
	}
	return true;
}

// sherpa-onnx opens model files from narrow (char) paths. An install folder with characters outside ASCII (a user
// name with accents, under AppData\Local\Programs) is passed as its short 8.3 form when Windows has one; otherwise in
// the ANSI code page, which is what a narrow path means to the C runtime.
std::string libraryPath(const fs::path &p)
{
	std::wstring w = p.wstring();
	if (!isAscii(w)) {
		const DWORD n = GetShortPathNameW(w.c_str(), nullptr, 0);
		if (n > 0) {
			std::wstring shortPath(n, L'\0');
			const DWORD got = GetShortPathNameW(w.c_str(), shortPath.data(), n);
			if (got > 0 && got < n) {
				shortPath.resize(got);
				if (isAscii(shortPath)) {
					w = shortPath;
				}
			}
		}
	}
	const int n = WideCharToMultiByte(CP_ACP, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
	if (n <= 1) {
		return {};
	}
	std::string out(static_cast<std::size_t>(n), '\0');
	WideCharToMultiByte(CP_ACP, 0, w.c_str(), -1, out.data(), n, nullptr, nullptr);
	out.resize(static_cast<std::size_t>(n - 1));
	return out;
}

bool readSmallFile(const fs::path &p, std::uintmax_t maxBytes, std::string *out)
{
	std::error_code ec;
	const auto size = fs::file_size(p, ec);
	if (ec || size == 0 || size > maxBytes) {
		return false;
	}
	std::ifstream in(p, std::ios::binary);
	std::ostringstream s;
	s << in.rdbuf();
	*out = s.str();
	return in.good() || in.eof();
}

} // namespace

bool modelFilesPresent(const fs::path &modelDir, fs::path *missing)
{
	for (const wchar_t *name : {kModelEncoder, kModelDecoder, kModelJoiner, kModelTokens, kModelBpeVocab}) {
		std::error_code ec;
		if (!fs::is_regular_file(modelDir / name, ec)) {
			*missing = modelDir / name;
			return false;
		}
	}
	return true;
}

bool readWav(const fs::path &file, std::vector<float> *samples, int *sampleRate, std::string *error)
{
	std::error_code ec;
	if (!fs::is_regular_file(file, ec)) {
		*error = "there is no WAV file " + toUtf8(file.wstring());
		return false;
	}
	std::string bytes;
	if (!readSmallFile(file, kWavMaxBytes, &bytes)) {
		*error = "the WAV file could not be read (empty, over 1 GB, or locked): " + toUtf8(file.wstring());
		return false;
	}
	const SherpaOnnxWave *wave = SherpaOnnxReadWaveFromBinaryData(bytes.data(), static_cast<int32_t>(bytes.size()));
	if (!wave || wave->num_samples <= 0 || wave->sample_rate <= 0) {
		if (wave) {
			SherpaOnnxFreeWave(wave);
		}
		*error = "not a 16-bit PCM WAV file: " + toUtf8(file.wstring());
		return false;
	}
	samples->assign(wave->samples, wave->samples + wave->num_samples);
	*sampleRate = wave->sample_rate;
	SherpaOnnxFreeWave(wave);
	return true;
}

std::unique_ptr<Spotter> Spotter::create(const SpotterConfig &config, std::string *error)
{
	fs::path missing;
	if (!modelFilesPresent(config.modelDir, &missing)) {
		*error = "the speech model is missing " + toUtf8(missing.wstring());
		return nullptr;
	}
	if (config.keywords.empty() || config.stagedKeywords.empty()) {
		*error = "there are no keywords to listen for";
		return nullptr;
	}
	std::string tokens;
	if (!readSmallFile(config.modelDir / kModelTokens, kTokensMaxBytes, &tokens)) {
		*error = "the speech model's tokens.txt could not be read";
		return nullptr;
	}
	// sherpa-onnx ends the process on a keyword piece its tokens lack; refuse first instead.
	if (!keywordsUseOnlyTokens(config.keywords, tokens) || !keywordsUseOnlyTokens(config.stagedKeywords, tokens)) {
		*error =
			"the keywords hold a word piece the speech model does not know (bpe.vocab and tokens.txt differ)";
		return nullptr;
	}
	const std::string encoder = libraryPath(config.modelDir / kModelEncoder);
	const std::string decoder = libraryPath(config.modelDir / kModelDecoder);
	const std::string joiner = libraryPath(config.modelDir / kModelJoiner);
	if (encoder.empty() || decoder.empty() || joiner.empty()) {
		*error = "the speech model's folder name cannot be passed to sherpa-onnx";
		return nullptr;
	}

	std::unique_ptr<Spotter> s(new Spotter());
	// Stage 0: the Full lines. Stage 1: the lead word alone and the phrases alone. Two spotters, so a Lead hit (and
	// the reset after it) in stage 1 never cuts a contiguous phrase short in stage 0.
	const std::string *texts[kStages] = {&config.keywords, &config.stagedKeywords};
	for (int i = 0; i < kStages; ++i) {
		SherpaOnnxKeywordSpotterConfig c;
		std::memset(&c, 0, sizeof(c));
		c.feat_config.sample_rate = kSpotterSampleRate;
		c.feat_config.feature_dim = 80;
		c.model_config.transducer.encoder = encoder.c_str();
		c.model_config.transducer.decoder = decoder.c_str();
		c.model_config.transducer.joiner = joiner.c_str();
		c.model_config.tokens_buf = tokens.c_str();
		c.model_config.tokens_buf_size = static_cast<int32_t>(tokens.size());
		c.model_config.num_threads = 1;
		c.model_config.provider = "cpu";
		c.model_config.debug = 0;
		c.max_active_paths = 4;
		c.num_trailing_blanks = 1;
		c.keywords_score = config.score;
		c.keywords_threshold = config.threshold;
		c.keywords_buf = texts[i]->c_str();
		c.keywords_buf_size = static_cast<int32_t>(texts[i]->size());

		s->stages_[i].spotter = SherpaOnnxCreateKeywordSpotter(&c);
		if (!s->stages_[i].spotter) {
			*error = "the speech model could not be loaded";
			return nullptr;
		}
		s->stages_[i].stream = SherpaOnnxCreateKeywordStream(s->stages_[i].spotter);
		if (!s->stages_[i].stream) {
			*error = "the keyword stream could not be made";
			return nullptr;
		}
	}
	return s;
}

Spotter::~Spotter()
{
	for (Stage &st : stages_) {
		if (st.stream) {
			SherpaOnnxDestroyOnlineStream(st.stream);
		}
		if (st.spotter) {
			SherpaOnnxDestroyKeywordSpotter(st.spotter);
		}
	}
}

void Spotter::accept(int sampleRate, const float *samples, std::size_t count, std::vector<std::string> *hits)
{
	// sherpa-onnx ends the process when one stream is given two sample rates.
	if (sampleRate <= 0 || (rate_ != 0 && sampleRate != rate_)) {
		return;
	}
	rate_ = sampleRate;
	while (count > 0) {
		const std::size_t n = count > kMaxChunk ? kMaxChunk : count;
		for (Stage &st : stages_) {
			SherpaOnnxOnlineStreamAcceptWaveform(st.stream, sampleRate, samples, static_cast<int32_t>(n));
			decode(st, hits);
		}
		samples += n;
		count -= n;
	}
}

void Spotter::finish(std::vector<std::string> *hits)
{
	const int rate = rate_ != 0 ? rate_ : kSpotterSampleRate; // the rate the stream was given, see accept()
	const std::vector<float> silence(static_cast<std::size_t>(rate) * 6 / 10, 0.0f); // 0.6 s
	for (Stage &st : stages_) {
		SherpaOnnxOnlineStreamAcceptWaveform(st.stream, rate, silence.data(),
						     static_cast<int32_t>(silence.size()));
		SherpaOnnxOnlineStreamInputFinished(st.stream);
		decode(st, hits);
	}
}

void Spotter::decode(Stage &st, std::vector<std::string> *hits)
{
	while (SherpaOnnxIsKeywordStreamReady(st.spotter, st.stream)) {
		SherpaOnnxDecodeKeywordStream(st.spotter, st.stream);
		const SherpaOnnxKeywordResult *r = SherpaOnnxGetKeywordResult(st.spotter, st.stream);
		if (r && r->keyword && r->keyword[0] != '\0') {
			hits->push_back(r->keyword);
			SherpaOnnxResetKeywordStream(st.spotter, st.stream);
		}
		if (r) {
			SherpaOnnxDestroyKeywordResult(r);
		}
	}
}

} // namespace cfwake
