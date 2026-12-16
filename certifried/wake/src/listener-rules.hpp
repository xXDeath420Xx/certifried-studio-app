#pragma once

// certifried-wake.exe's pure helpers (wake-to-open design A), split out of main.cpp, spotter.cpp and tray.cpp so they
// are unit tested (tests/listener-rules-test.cpp): the command line, the tray's words, the --file output and the check
// that keeps sherpa-onnx from ending the process over a word piece it does not know. No Win32, no sherpa-onnx.
// Text is UTF-8.

#include "wake-core.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cfwake {

// The spotter's values, tuned in Task 8 with certifried/tools/wake-check.mjs over the corpus that
// certifried/wake/tests/corpus makes (.superpowers/sdd/2026-12-16-wake-to-open/task-8-report.md). A larger threshold is
// stricter; a larger score makes the keywords easier to reach. kDefaultThreshold is the Full lines' (lead word and
// phrase in one go), kDefaultLeadThreshold the lead word's alone and kDefaultTailThreshold the phrase's alone (two-stage
// spotting, wake-core.hpp LeadArm); --threshold sets the Full lines and sherpa-onnx's own default.
//   Score 0.5: score 1.0 (and 0.75) fired the Full lines on "computer open Steam" under game audio at every threshold
//   up to 0.4; 0.5 fired on nothing from 0.1 to 0.8. Full 0.4: inside the flat stretch 0.1-0.6, clear of the drop
//   at 0.7. Lead and Tail (ruling R15): the lead word alone is heard often in chat ("my computer crashed"), and chat
//   then says "start the studio recording"; with the Tail at 0.7 or below, such pairs 2.2-4 s apart fired. Tail 0.8
//   fired on nothing at any window from 2 to 4 s; lead 0.5-0.7 made no difference, 0.5 is used. The window
//   (kDefaultLeadWindowMs) is 2 s, the shortest tried, as a second guard (the closest chat pair was 2.2 s apart).
//   Favours misses over false opens (anti-goal 1).
inline constexpr float kDefaultThreshold = 0.4f;
inline constexpr float kDefaultLeadThreshold = 0.5f;
inline constexpr float kDefaultTailThreshold = 0.8f;
inline constexpr float kDefaultKeywordsScore = 0.5f;

// The tray's words (Global Constraints, exact).
inline constexpr char kMenuOpenNow[] = "Open the Studio now";
inline constexpr char kMenuStopUntilSignIn[] = "Stop listening until next sign-in";
inline constexpr char kMenuTurnOff[] = "Turn off";
inline constexpr char kNoticeCouldNotOpen[] = "Couldn't open CertiFried Studio";
// Not in the Global Constraints (the builder's words): the notice's second line, and the tooltip when the listener
// cannot listen at all (no speech model, or not even "computer" can be spelled in its word pieces; ruling R8).
inline constexpr char kNoticeSeeLog[] = "The reason is in wake.log.";
inline constexpr char kCannotListen[] = "Can't listen for the open phrase (see wake.log)";
// A notification-area tooltip holds 127 UTF-16 units.
inline constexpr std::size_t kTooltipMaxUnits = 127;

enum class RunMode { Listen, File };

struct Options {
	RunMode mode = RunMode::Listen;
	bool dryRun = false;                          // --dry-run: a hit is printed and logged, nothing is started
	std::string file;                             // --file <wav>
	std::string modelDir;                         // --model <dir>; "" = <exe dir>\wake-model
	std::optional<std::string> lead;              // --lead <word>; otherwise wake.json's (--file: "computer")
	float threshold = kDefaultThreshold;          // --threshold <0..1, exclusive>: the Full lines
	float leadThreshold = kDefaultLeadThreshold;  // --lead-threshold <0..1, exclusive>: the lead word alone
	float tailThreshold = kDefaultTailThreshold;  // --tail-threshold <0..1, exclusive>: the phrase alone
	std::int64_t windowMs = kDefaultLeadWindowMs; // --window <seconds, above 0, at most 10>: lead word to phrase
	float score = kDefaultKeywordsScore;          // --score <0..10, exclusive of 0>
	bool verbose = false;                         // --verbose (--file only): every spotter hit on stderr
	std::string error;                            // not empty: the command line is wrong, and this says how
};

// args: the command line after the program name, as UTF-8. Never throws.
Options parseOptions(const std::vector<std::string> &args);

// "Listening for '<lead>, open the Studio'" + " — mic: <mic>" (when a mic is open) + " (using \"computer\")" (when the
// person's lead word could not be used). The mic name is shortened with "…" so the whole fits kTooltipMaxUnits; when
// even the phrase does not fit, it is cut at kTooltipMaxUnits.
std::string tooltipText(const std::string &leadUsed, const std::string &micName, bool fellBack);

// "hit <seconds, 2 decimals> <keyword>", the --file output line (Task 8's check tool reads it).
std::string hitLine(double seconds, const std::string &keyword);

// sherpa-onnx ends the whole process when a keyword holds a piece its tokens.txt lacks, so the keywords are checked
// first. keywords: buildKeywords' lines ("<pieces> #<threshold> @<alias>"); tokensTxt: the model's tokens.txt ("piece
// id" per line). True when every line has at least one piece and every piece is a token.
bool keywordsUseOnlyTokens(const std::string &keywords, const std::string &tokensTxt);

} // namespace cfwake
