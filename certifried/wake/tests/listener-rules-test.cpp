// certifried-wake.exe's pure helpers (wake-to-open Task 5, src/listener-rules.hpp): the command line, the tray's
// words, the --file output line, the keywords-vs-tokens check, and the names shared with the bridge
// (certifried/shared/wake-names.hpp). No model, no mic, no window.

#include "listener-rules.hpp"
#include "wake-core.hpp"

#include "../../shared/wake-names.hpp"

#include "check.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifndef CF_WAKE_FIXTURE_DIR
#error "CF_WAKE_FIXTURE_DIR must name certifried/wake/tests/fixtures"
#endif

using namespace cfwake;

namespace {

// U+2014 EM DASH and U+2026 HORIZONTAL ELLIPSIS, as UTF-8.
#define EM "\xE2\x80\x94"
#define ELLIPSIS "\xE2\x80\xA6"
#define WS "\xE2\x96\x81"

std::size_t utf16Units(const std::string &s)
{
	std::size_t n = 0;
	for (unsigned char c : s) {
		if ((c & 0xC0) != 0x80) {
			n += (c >= 0xF0) ? 2 : 1;
		}
	}
	return n;
}

void options_parse()
{
	Options o = parseOptions({});
	CHECK(o.error.empty());
	CHECK(o.mode == RunMode::Listen);
	CHECK(!o.dryRun);
	CHECK(o.modelDir.empty());
	CHECK(!o.lead.has_value());
	CHECK(o.threshold == kDefaultThreshold);
	CHECK(o.leadThreshold == kDefaultLeadThreshold);
	CHECK(o.tailThreshold == kDefaultTailThreshold);
	CHECK(o.windowMs == kDefaultLeadWindowMs);
	CHECK(o.score == kDefaultKeywordsScore);
	CHECK(!o.verbose);

	o = parseOptions({"--dry-run"});
	CHECK(o.error.empty() && o.mode == RunMode::Listen && o.dryRun);

	o = parseOptions({"--file", "C:\\a b\\phrase.wav", "--model", "D:\\m", "--threshold", "0.4", "--score", "1.5",
			  "--lead", "hey jarvis"});
	CHECK(o.error.empty());
	CHECK(o.mode == RunMode::File);
	CHECK(o.file == "C:\\a b\\phrase.wav");
	CHECK(o.modelDir == "D:\\m");
	CHECK(o.threshold > 0.399f && o.threshold < 0.401f);
	CHECK(o.score > 1.499f && o.score < 1.501f);
	CHECK(o.lead && *o.lead == "hey jarvis");

	// The two-stage tuning options (ruling R15).
	o = parseOptions({"--file", "a.wav", "--lead-threshold", "0.6", "--tail-threshold", "0.2", "--window", "2.5",
			  "--verbose"});
	CHECK(o.error.empty());
	CHECK(o.leadThreshold > 0.599f && o.leadThreshold < 0.601f);
	CHECK(o.tailThreshold > 0.199f && o.tailThreshold < 0.201f);
	CHECK(o.windowMs == 2500);
	CHECK(o.verbose);

	// Wrong command lines say what is wrong.
	for (const std::vector<std::string> &bad : std::vector<std::vector<std::string>>{
		     {"--file"},
		     {"--file", ""},
		     {"--model"},
		     {"--threshold", "0"},
		     {"--threshold", "1"},
		     {"--threshold", "-0.2"},
		     {"--threshold", "0.3x"},
		     {"--threshold", "nan"},
		     {"--threshold", "inf"},
		     {"--score", "0"},
		     {"--score", "11"},
		     {"--lead-threshold", "1"},
		     {"--tail-threshold", "0"},
		     {"--file", "a.wav", "--tail-threshold", "0.2", "--tail-threshold", "0.3"},
		     {"--window", "0"},
		     {"--window", "11"},
		     {"--window", "x"},
		     {"--verbose"}, // --verbose is for --file
		     {"--file", "a.wav", "--verbose", "--verbose"},
		     {"--lead"},
		     {"--bogus"},
		     {"file.wav"},
		     {"--file", "a.wav",
		      "--dry-run"}, // --dry-run is for listening; --file never starts anything anyway
		     {"--dry-run", "--dry-run"},
		     {"--file", "a.wav", "--file", "b.wav"},
	     }) {
		const Options bo = parseOptions(bad);
		CHECK(!bo.error.empty());
	}
}

void tooltip_copy()
{
	CHECK(tooltipText("computer", "", false) == "Listening for 'computer, open the Studio'");
	CHECK(tooltipText("computer", "Microphone (USB Audio)", false) ==
	      "Listening for 'computer, open the Studio' " EM " mic: Microphone (USB Audio)");
	CHECK(tooltipText("computer", "Voicemeeter Out B1 (VB-Audio Voicemeeter VAIO)", true) ==
	      "Listening for 'computer, open the Studio' " EM
	      " mic: Voicemeeter Out B1 (VB-Audio Voicemeeter VAIO) (using \"computer\")");
	CHECK(tooltipText("hey jarvis", "", false) == "Listening for 'hey jarvis, open the Studio'");
	CHECK(tooltipText("computer", "", true) == "Listening for 'computer, open the Studio' (using \"computer\")");

	// A long mic name is shortened so the tooltip fits, keeping the fallback note.
	const std::string longMic(200, 'M');
	const std::string t = tooltipText("computer", longMic, true);
	CHECK(utf16Units(t) == kTooltipMaxUnits);
	CHECK(t.rfind("Listening for 'computer, open the Studio' " EM " mic: MMM", 0) == 0);
	CHECK(t.size() > 22 && t.substr(t.size() - 22) == ELLIPSIS " (using \"computer\")");
	// Non-ASCII names are cut at a character, never inside one.
	std::string accented;
	for (int i = 0; i < 100; ++i) {
		accented += "\xC3\xA9";         // é
		accented += "\xF0\x9F\x8E\xA4"; // 🎤 (two UTF-16 units)
	}
	const std::string a = tooltipText("computer", accented, false);
	CHECK(utf16Units(a) <= kTooltipMaxUnits);
	CHECK(a.size() > 3 && a.substr(a.size() - 3) == ELLIPSIS);
	// The longest lead word (32 characters) with a long name still fits.
	const std::string l = tooltipText(std::string(32, 'w'), longMic, true);
	CHECK(utf16Units(l) <= kTooltipMaxUnits);

	CHECK(std::string(kMenuOpenNow) == "Open the Studio now");
	CHECK(std::string(kMenuStopUntilSignIn) == "Stop listening until next sign-in");
	CHECK(std::string(kMenuTurnOff) == "Turn off");
	CHECK(std::string(kNoticeCouldNotOpen) == "Couldn't open CertiFried Studio");
	CHECK(utf16Units(kCannotListen) <= kTooltipMaxUnits);
}

void hit_lines()
{
	CHECK(hitLine(3.2, "computer_open_the_studio") == "hit 3.20 computer_open_the_studio");
	CHECK(hitLine(0.0, "x") == "hit 0.00 x");
	CHECK(hitLine(125.456, "computer_launch_the_studio") == "hit 125.46 computer_launch_the_studio");
}

void keywords_against_tokens()
{
	std::ifstream in(std::string(CF_WAKE_FIXTURE_DIR) + "/bpe.vocab", std::ios::binary);
	std::stringstream vocabText;
	vocabText << in.rdbuf();
	// tokens.txt is "piece id" per line; the model's has the same 500 pieces as bpe.vocab (fixtures/ORIGIN.txt).
	std::string tokens;
	{
		std::istringstream lines(vocabText.str());
		std::string line;
		int id = 0;
		while (std::getline(lines, line)) {
			const auto tab = line.find('\t');
			if (tab != std::string::npos) {
				tokens += line.substr(0, tab) + " " + std::to_string(id++) + "\n";
			}
		}
	}
	const auto v = BpeVocab::parse(vocabText.str());
	CHECK(v.has_value());
	if (!v) {
		return;
	}
	const Keywords k = buildKeywords(*v, "hey jarvis", kDefaultThreshold);
	CHECK(!k.text.empty());
	CHECK(keywordsUseOnlyTokens(k.text, tokens));
	CHECK(keywordsUseOnlyTokens(buildKeywords(*v, "computer", 0.3f).text, tokens));
	// Every kind of line (Full, Lead, Tail) is made of the model's tokens.
	const Keywords both = buildKeywords(
		*v, "computer", KeywordThresholds{kDefaultThreshold, kDefaultLeadThreshold, kDefaultTailThreshold});
	CHECK(keywordsUseOnlyTokens(both.text, tokens));
	CHECK(keywordsUseOnlyTokens(both.staged, tokens));
	CHECK(keywordsUseOnlyTokens(k.staged, tokens));

	CHECK(keywordsUseOnlyTokens(WS "COMP U TER #0.25 @computer", "<blk> 0\n" WS "COMP 1\nU 2\nTER 3\n"));
	CHECK(keywordsUseOnlyTokens(WS "COMP U TER :1.5 #0.25 @computer", "<blk> 0\n" WS "COMP 1\nU 2\nTER 3\n"));
	CHECK(keywordsUseOnlyTokens(WS "COMP U TER", "<blk> 0\r\n" WS "COMP 1\r\nU 2\r\nTER 3\r\n")); // CRLF
	CHECK(!keywordsUseOnlyTokens(WS "COMP U TERX #0.25 @computer", "<blk> 0\n" WS "COMP 1\nU 2\nTER 3\n"));
	CHECK(!keywordsUseOnlyTokens("#0.25 @computer", WS "COMP 1\n"));   // a line with no pieces
	CHECK(!keywordsUseOnlyTokens("", WS "COMP 1\n"));                  // no lines
	CHECK(!keywordsUseOnlyTokens(WS "COMP", ""));                      // no tokens
	CHECK(!keywordsUseOnlyTokens(WS "COMP\n\nU", WS "COMP 1\nU 2\n")); // an empty line
}

void shared_names()
{
	CHECK(std::wstring(cf_wake_names::kRunKey) == L"Software\\Microsoft\\Windows\\CurrentVersion\\Run");
	CHECK(std::wstring(cf_wake_names::kRunValue) == L"CertiFried Studio wake");
	CHECK(std::wstring(cf_wake_names::kWindowClass) == L"CertiFriedWake");
	CHECK(std::wstring(cf_wake_names::kMutex) == L"Local\\CertiFriedStudio-Wake");
	CHECK(std::wstring(cf_wake_names::kDataFolder) == L"CertiFried Studio App");
	CHECK(std::wstring(cf_wake_names::kWakeJson) == L"wake.json");
	CHECK(std::wstring(cf_wake_names::kLogFolder) == L"logs");
	CHECK(std::wstring(cf_wake_names::kLogFile) == L"wake.log");
}

} // namespace

int main()
{
	std::printf("options_parse\n");
	options_parse();
	std::printf("tooltip_copy\n");
	tooltip_copy();
	std::printf("hit_lines\n");
	hit_lines();
	std::printf("keywords_against_tokens\n");
	keywords_against_tokens();
	std::printf("shared_names\n");
	shared_names();
	return CHECK_RESULT();
}
