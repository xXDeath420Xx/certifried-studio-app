#pragma once

// certifried-wake.exe's pure core (wake-to-open design A, certifried/docs/specs/2026-12-16-wake-to-open-design.md):
// the spotter's keywords for "<lead>, open the Studio" and their word pieces, the listener's wake.json, when it may
// listen, and what a hit or a tick does. No sherpa-onnx, no Win32, no clock: times are passed in, in milliseconds.
// Unit tested in tests/wake-core-test.cpp.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cfwake {

inline constexpr char kDefaultLeadWord[] = "computer";
inline constexpr char kDefaultEndpoint[] = "default";               // Windows' default recording device
inline constexpr char kCommunicationsEndpoint[] = "communications"; // its default communications device
// A lead word longer than this (in characters) or with more words falls back to "computer".
inline constexpr std::size_t kMaxLeadChars = 32;
inline constexpr std::size_t kMaxLeadWords = 3;
// After a launch, further hits are ignored for this long; the app's mutex must appear within the watch.
inline constexpr std::int64_t kCooldownMs = 15000;
inline constexpr std::int64_t kLaunchWatchMs = 30000;

// The KWS model's word pieces and their scores: bpe.vocab, one "piece<TAB>score" per line (sentencepiece's .vocab
// format). The gigaspeech model's bpe.model is a sentencepiece unigram model, so the scores are log-probabilities.
// Control pieces (<blk>, <sos/eos>, <unk>) are left out: they never appear in a keyword.
struct BpeVocab {
	std::unordered_map<std::string, float> scores;
	std::size_t maxPieceChars = 0; // the longest piece, in characters

	// nullopt when the file is missing, unreadable, larger than 4 MB or not a valid vocabulary.
	static std::optional<BpeVocab> load(const std::filesystem::path &bpeVocab);
	// The same from the file's text. Blank lines are skipped; any other malformed line makes the whole text invalid.
	static std::optional<BpeVocab> parse(std::string_view text);
};

// The word pieces sherpa-onnx's text2token (sentencepiece) gives for an upper-cased word: "▁" + word, split into the
// pieces whose scores add up highest (sentencepiece's unigram Viterbi, with its float sums and tie order). White space
// separates words, each with its own "▁". nullopt when there is no word, the text is not UTF-8, or any character is
// not in the vocabulary (lower case, accents, other scripts, emoji, most punctuation).
std::optional<std::vector<std::string>> bpeEncode(const BpeVocab &v, const std::string &word);

// The spotter's keywords (sherpa-onnx keywords_buf): one line per phrase, "<pieces> #<threshold> @<alias>", lines
// joined by "\n". sherpa-onnx reads every space-separated word after the pieces as a token or a :/#/@ option, so the
// alias "<lead> open the studio" is written with "_" for its spaces (@computer_open_the_studio).
struct Keywords {
	std::string text;      // "" only when even "computer" cannot be encoded (a broken vocabulary)
	std::string leadUsed;  // the lead word the lines use, as the person wrote it (trimmed, single spaces)
	bool fellBack = false; // the lead word could not be used, so "computer" is
};

// The phrases after the lead word, in keyword order.
inline constexpr const char *kPhraseTails[] = {"open the studio", "open studio", "start the studio",
					       "launch the studio"};

// Falls back to "computer" (fellBack) when the lead word is empty, longer than kMaxLeadChars characters or
// kMaxLeadWords words, or cannot be encoded. ASCII letters are upper-cased for the model.
Keywords buildKeywords(const BpeVocab &v, const std::string &leadWord, float threshold);

// %LOCALAPPDATA%\CertiFried Studio App\wake.json, written by the app (the bridge's wake/wake-config.hpp):
// { "version": 1, "leadWord", "endpointId", "deviceName" }.
struct WakeFile {
	std::string leadWord = kDefaultLeadWord;
	std::string endpointId = kDefaultEndpoint;
	std::string deviceName;
};

// Lenient: text that is not a JSON object gives the defaults; a field that is missing, not a string or empty keeps its
// default (deviceName: ""). Never throws.
WakeFile parseWakeFile(const std::string &json);

// The mic is open only while neither Studio is running (Local\CertiFriedStudio-App, Local\CertiFriedStudio-Electron)
// and no update of the app is being installed (Local\CertiFriedStudioApp-UpdateInstalling, held by Setup: the app
// cannot start then, so nothing is opened, and the mic stays closed as while a Studio runs).
bool shouldListen(bool appMutex, bool electronMutex, bool updateMutex);

enum class HitAction { Launch, Ignore };
enum class TickAction { None, NotifyFailed };

// A hit launches the app unless one did in the last kCooldownMs. After a launch the caller reports how starting the
// process went; tick() then says to show "Couldn't open CertiFried Studio" once: on the first tick after a failed
// start, or when the app's mutex has not been seen kLaunchWatchMs after a successful one.
class WakeState {
public:
	HitAction onHit(std::int64_t nowMs);
	void onLaunchResult(bool ok, std::int64_t nowMs);
	TickAction tick(std::int64_t nowMs, bool appMutexSeen);

private:
	std::optional<std::int64_t> lastLaunchMs_;
	std::optional<std::int64_t> watchSinceMs_;
	bool failedLaunch_ = false;
};

} // namespace cfwake
