// certifried-wake-core (wake-to-open Task 4): the keywords and their word pieces against sherpa-onnx's own text2token
// (fixtures/bpe-pairs.txt, fixtures/bpe.vocab; see fixtures/ORIGIN.txt), wake.json, when the listener listens, and the
// hit/launch state. No model, no mic, no clock.

#include "wake-core.hpp"

#include "check.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifndef CF_WAKE_FIXTURE_DIR
#error "CF_WAKE_FIXTURE_DIR must name certifried/wake/tests/fixtures"
#endif

// U+2581, the word-start mark in the model's pieces.
#define WS "\xE2\x96\x81"

using namespace cfwake;

namespace {

std::filesystem::path fixture(const char *name)
{
	return std::filesystem::path(CF_WAKE_FIXTURE_DIR) / name;
}

std::string joined(const std::vector<std::string> &pieces)
{
	std::string out;
	for (const auto &p : pieces) {
		if (!out.empty()) {
			out += ' ';
		}
		out += p;
	}
	return out;
}

std::vector<std::string> lines(const std::string &text)
{
	std::vector<std::string> out;
	std::istringstream in(text);
	std::string line;
	while (std::getline(in, line)) {
		out.push_back(line);
	}
	return out;
}

bool encodesTo(const BpeVocab &v, const std::string &word, const std::string &pieces)
{
	const auto got = bpeEncode(v, word);
	if (!got || joined(*got) != pieces) {
		std::fprintf(stderr, "  '%s' -> '%s', expected '%s'\n", word.c_str(),
			     got ? joined(*got).c_str() : "(nullopt)", pieces.c_str());
		return false;
	}
	return true;
}

void bpe_matches_text2token(const BpeVocab &v)
{
	std::ifstream in(fixture("bpe-pairs.txt"), std::ios::binary);
	CHECK(in.good());
	int pairs = 0;
	std::string line;
	while (std::getline(in, line)) {
		if (!line.empty() && line.back() == '\r') {
			line.pop_back();
		}
		if (line.empty() || line[0] == '#') {
			continue;
		}
		const auto tab = line.find('\t');
		CHECK(tab != std::string::npos);
		if (tab == std::string::npos) {
			continue;
		}
		CHECK(encodesTo(v, line.substr(0, tab), line.substr(tab + 1)));
		++pairs;
	}
	CHECK(pairs >= 28);

	// The brief's phrases, spelled out here too.
	CHECK(encodesTo(v, "COMPUTER", WS "COMP U TER"));
	CHECK(encodesTo(v, "NOVA", WS "NO V A"));
	CHECK(encodesTo(v, "LAUNCH THE STUDIO", WS "LA UN CH " WS "THE " WS "ST U DI O"));
	// Extra white space between words changes nothing (text2token removes it).
	CHECK(encodesTo(v, "  OPEN \t STUDIO ", WS "O P EN " WS "ST U DI O"));
}

void bpe_rejects()
{
	const auto v = BpeVocab::load(fixture("bpe.vocab"));
	CHECK(v.has_value());
	if (!v) {
		return;
	}
	CHECK(v->scores.size() == 497); // 500 pieces less <blk>, <sos/eos>, <unk>
	CHECK(v->scores.count("<unk>") == 0);
	CHECK(!bpeEncode(*v, "").has_value());
	CHECK(!bpeEncode(*v, "   ").has_value());
	CHECK(!bpeEncode(*v, "computer").has_value());         // lower case is not in the model
	CHECK(!bpeEncode(*v, "R2D2").has_value());             // nor are digits
	CHECK(!bpeEncode(*v, "CAF\xC3\x89").has_value());      // CAFÉ
	CHECK(!bpeEncode(*v, "\xF0\x9F\x98\x80").has_value()); // an emoji
	CHECK(!bpeEncode(*v, "ABC\xFF").has_value());          // not UTF-8
	CHECK(!bpeEncode(*v, "<UNK>").has_value());            // control pieces are never used

	CHECK(!BpeVocab::load(fixture("no-such-file.vocab")).has_value());
	CHECK(!BpeVocab::parse("").has_value());
	CHECK(!BpeVocab::parse("A\t-1\nB -2\n").has_value());        // no tab
	CHECK(!BpeVocab::parse("A\t-1\nB\tx\n").has_value());        // not a number
	CHECK(!BpeVocab::parse("A\t-1\nA\t-2\n").has_value());       // the same piece twice
	CHECK(!BpeVocab::parse("<blk>\t0\n<unk>\t0\n").has_value()); // nothing usable
	const auto tiny = BpeVocab::parse("\xEF\xBB\xBF<unk>\t0\r\n" WS "\t-1\r\nA\t-2\r\n\r\nB\t-3\r\nAB\t-1.5\r\n");
	CHECK(tiny.has_value());
	if (tiny) {
		CHECK(tiny->scores.size() == 4);
		CHECK(tiny->maxPieceChars == 2);
		CHECK(encodesTo(*tiny, "AB", WS " AB"));
		CHECK(encodesTo(*tiny, "BA", WS " B A"));
	}
}

// The four Full phrases, the lead word alone and the four phrases alone (two-stage spotting, ruling R15).
void keywords_four_phrases(const BpeVocab &v)
{
	const Keywords k = buildKeywords(v, "computer", 0.25f);
	CHECK(k.leadUsed == "computer");
	CHECK(!k.fellBack);
	const std::vector<std::string> wantFull = {
		WS "COMP U TER " WS "O P EN " WS "THE " WS "ST U DI O #0.25 @computer_open_the_studio",
		WS "COMP U TER " WS "O P EN " WS "ST U DI O #0.25 @computer_open_studio",
		WS "COMP U TER " WS "START " WS "THE " WS "ST U DI O #0.25 @computer_start_the_studio",
		WS "COMP U TER " WS "LA UN CH " WS "THE " WS "ST U DI O #0.25 @computer_launch_the_studio",
	};
	const std::vector<std::string> wantStaged = {
		WS "COMP U TER #0.25 @lead.computer",
		WS "O P EN " WS "THE " WS "ST U DI O #0.25 @tail.open_the_studio",
		WS "O P EN " WS "ST U DI O #0.25 @tail.open_studio",
		WS "START " WS "THE " WS "ST U DI O #0.25 @tail.start_the_studio",
		WS "LA UN CH " WS "THE " WS "ST U DI O #0.25 @tail.launch_the_studio",
	};
	CHECK(lines(k.text) == wantFull);
	CHECK(lines(k.staged) == wantStaged);
	// a trailing empty line would be an empty keyword
	CHECK(!k.text.empty() && k.text.back() != '\n');
	CHECK(!k.staged.empty() && k.staged.back() != '\n');

	// The threshold is written exactly as sherpa-onnx reads it back.
	const Keywords k3 = buildKeywords(v, "computer", 0.3f);
	CHECK(lines(k3.text).size() == 4);
	CHECK(lines(k3.staged).size() == 5);
	CHECK(k3.text.find(" #0.3 @computer_open_the_studio") != std::string::npos);

	// Each kind of line has its own threshold.
	const Keywords kinds = buildKeywords(v, "computer", KeywordThresholds{0.4f, 0.55f, 0.3f});
	CHECK(lines(kinds.text)[0] == WS "COMP U TER " WS "O P EN " WS "THE " WS
					 "ST U DI O #0.4 @computer_open_the_studio");
	CHECK(lines(kinds.staged)[0] == WS "COMP U TER #0.55 @lead.computer");
	CHECK(lines(kinds.staged)[4] == WS "LA UN CH " WS "THE " WS "ST U DI O #0.3 @tail.launch_the_studio");

	// Other lead words: trimmed, case kept for the alias, upper-cased for the model; up to 3 words.
	const Keywords j = buildKeywords(v, "  Jarvis \t", 0.25f);
	CHECK(j.leadUsed == "Jarvis");
	CHECK(!j.fellBack);
	CHECK(lines(j.text).size() == 4);
	CHECK(lines(j.text)[0] == WS "JA R VI S " WS "O P EN " WS "THE " WS "ST U DI O #0.25 @Jarvis_open_the_studio");
	CHECK(lines(j.staged)[0] == WS "JA R VI S #0.25 @lead.Jarvis");
	CHECK(lines(j.staged)[1] == wantStaged[1]); // the phrases alone do not depend on the lead word

	const Keywords h = buildKeywords(v, "hey  jarvis", 0.25f);
	CHECK(h.leadUsed == "hey jarvis");
	CHECK(!h.fellBack);
	CHECK(lines(h.text).size() == 4);
	CHECK(lines(h.text)[1] == WS "HE Y " WS "JA R VI S " WS "O P EN " WS "ST U DI O #0.25 @hey_jarvis_open_studio");
	CHECK(lines(h.staged)[0] == WS "HE Y " WS "JA R VI S #0.25 @lead.hey_jarvis");

	const Keywords three = buildKeywords(v, "okay hey computer", 0.25f);
	CHECK(three.leadUsed == "okay hey computer");
	CHECK(!three.fellBack);

	const Keywords apostrophe = buildKeywords(v, "it's", 0.25f);
	CHECK(!apostrophe.fellBack);
	CHECK(lines(apostrophe.text)[0] == WS "IT ' S " WS "O P EN " WS "THE " WS
					      "ST U DI O #0.25 @it's_open_the_studio");

	const Keywords at32 = buildKeywords(v, std::string(32, 'a'), 0.25f);
	CHECK(!at32.fellBack);
	CHECK(at32.leadUsed == std::string(32, 'a'));
}

void unencodable_lead_falls_back(const BpeVocab &v)
{
	const Keywords computerK = buildKeywords(v, "computer", 0.25f);
	const std::string computer = computerK.text;
	const std::vector<std::string> bad = {
		"\xC3\xA9\xF0\x9F\x98\x80",                                                 // "é😀"
		"",                                                                         // empty
		"   ",                                                                      // only white space
		"\xD0\xBA\xD0\xBE\xD0\xBC\xD0\xBF\xD1\x8C\xD1\x8E\xD1\x82\xD0\xB5\xD1\x80", // "компьютер"
		std::string(40, 'a'),                                                       // 40 characters
		std::string(33, 'a'),                                                       // one over the limit
		"okay hey there computer",                                                  // 4 words
		"r2d2",         // digits are not in the model
		"comp\xFFuter", // not UTF-8
	};
	for (const auto &lead : bad) {
		const Keywords k = buildKeywords(v, lead, 0.25f);
		CHECK(k.leadUsed == "computer");
		CHECK(k.fellBack);
		CHECK(k.text == computer);
		CHECK(k.staged == computerK.staged);
	}

	// A vocabulary that cannot even spell "computer": no keywords at all.
	const auto tiny = BpeVocab::parse(WS "\t-1\nA\t-2\n");
	CHECK(tiny.has_value());
	if (tiny) {
		const Keywords k = buildKeywords(*tiny, "a", 0.25f);
		CHECK(k.text.empty());
		CHECK(k.staged.empty()); // R8: nothing to listen for at all
		CHECK(k.fellBack);
	}
}

void keyword_kinds()
{
	CHECK(keywordKind("computer_open_the_studio") == KeywordKind::Full);
	CHECK(keywordKind("hey_jarvis_launch_the_studio") == KeywordKind::Full);
	CHECK(keywordKind("lead_open_the_studio") == KeywordKind::Full); // a lead word "lead" is still Full
	CHECK(keywordKind("lead.computer") == KeywordKind::Lead);
	CHECK(keywordKind("lead.hey_jarvis") == KeywordKind::Lead);
	CHECK(keywordKind("tail.open_the_studio") == KeywordKind::Tail);
	CHECK(keywordKind("") == KeywordKind::Unknown);
	CHECK(keywordKind("lead.") == KeywordKind::Unknown);
	CHECK(keywordKind("tail.") == KeywordKind::Unknown);
	CHECK(keywordKind("other.thing") == KeywordKind::Unknown);
}

// LeadArm (ruling R15): a phrase alone opens the Studio only within the window after the lead word alone.
void lead_arm_two_stage()
{
	const std::int64_t t0 = 1000000;
	using Fire = std::optional<std::string>;

	// Phrase within the window fires, named as the full phrase.
	{
		LeadArm a(3000);
		CHECK(a.onKeyword("lead.computer", t0) == Fire());
		CHECK(a.onKeyword("tail.open_the_studio", t0 + 2500) == Fire("computer_open_the_studio"));
	}
	// Exactly at the window's end still fires; 1 ms after does not.
	{
		LeadArm a(3000);
		a.onKeyword("lead.computer", t0);
		CHECK(a.onKeyword("tail.start_the_studio", t0 + 3000) == Fire("computer_start_the_studio"));
		LeadArm b(3000);
		b.onKeyword("lead.computer", t0);
		CHECK(b.onKeyword("tail.start_the_studio", t0 + 3001) == Fire());
	}
	// Phrase after the window does not fire.
	{
		LeadArm a(3000);
		a.onKeyword("lead.computer", t0);
		CHECK(a.onKeyword("tail.open_the_studio", t0 + 9000) == Fire());
	}
	// Phrase alone (no lead word) never fires, at any time.
	{
		LeadArm a(3000);
		for (std::int64_t t = 0; t < 60000; t += 500) {
			CHECK(a.onKeyword("tail.open_the_studio", t0 + t) == Fire());
			CHECK(a.onKeyword("tail.open_studio", t0 + t) == Fire());
		}
	}
	// Lead word alone never fires, however often.
	{
		LeadArm a(3000);
		for (std::int64_t t = 0; t < 60000; t += 700) {
			CHECK(a.onKeyword("lead.computer", t0 + t) == Fire());
		}
	}
	// Two phrases after one lead word: one fire.
	{
		LeadArm a(3000);
		a.onKeyword("lead.computer", t0);
		CHECK(a.onKeyword("tail.open_the_studio", t0 + 1000) == Fire("computer_open_the_studio"));
		CHECK(a.onKeyword("tail.open_the_studio", t0 + 1500) == Fire());
		CHECK(a.onKeyword("tail.open_the_studio", t0 + 3900) == Fire());
		// A fresh lead word arms again.
		a.onKeyword("lead.computer", t0 + 4000);
		CHECK(a.onKeyword("tail.launch_the_studio", t0 + 4600) == Fire("computer_launch_the_studio"));
	}
	// The full phrase still fires, armed or not, and uses an arm up.
	{
		LeadArm a(3000);
		CHECK(a.onKeyword("computer_open_the_studio", t0) == Fire("computer_open_the_studio"));
		a.onKeyword("lead.computer", t0 + 5000);
		CHECK(a.onKeyword("computer_open_studio", t0 + 6000) == Fire("computer_open_studio"));
		CHECK(a.onKeyword("tail.open_studio", t0 + 6300) == Fire());
	}
	// One phrase heard by both stages fires once, whichever stage reports first.
	{
		LeadArm a(3000);
		a.onKeyword("lead.computer", t0);
		CHECK(a.onKeyword("computer_open_the_studio", t0 + 1600) == Fire("computer_open_the_studio"));
		CHECK(a.onKeyword("tail.open_the_studio", t0 + 1600) == Fire());
		LeadArm b(3000);
		b.onKeyword("lead.computer", t0);
		CHECK(b.onKeyword("tail.open_the_studio", t0 + 1600) == Fire("computer_open_the_studio"));
		CHECK(b.onKeyword("computer_open_the_studio", t0 + 1700) == Fire());
		// A second saying 2 s or more later is a new phrase (the listener's 15 s cooldown then decides).
		CHECK(b.onKeyword("computer_open_the_studio", t0 + 1600 + kSamePhraseMs) ==
		      Fire("computer_open_the_studio"));
	}
	// A later lead word re-arms from its own time (and its own alias).
	{
		LeadArm a(3000);
		a.onKeyword("lead.computer", t0);
		a.onKeyword("lead.hey_jarvis", t0 + 2500);
		CHECK(a.onKeyword("tail.open_the_studio", t0 + 5000) == Fire("hey_jarvis_open_the_studio"));
	}
	// Unknown aliases and a clock that went back do nothing.
	{
		LeadArm a(3000);
		CHECK(a.onKeyword("", t0) == Fire());
		CHECK(a.onKeyword("other.thing", t0) == Fire());
		a.onKeyword("lead.computer", t0);
		CHECK(a.onKeyword("tail.open_the_studio", t0 - 10) == Fire());
	}
	// The default window.
	{
		LeadArm a;
		a.onKeyword("lead.computer", t0);
		CHECK(a.onKeyword("tail.open_the_studio", t0 + kDefaultLeadWindowMs) ==
		      Fire("computer_open_the_studio"));
	}
}

void wake_file_lenient()
{
	for (const char *text :
	     {"{", "", "[]", "null", "\"computer\"", "{\"leadWord\": 5, \"endpointId\": [], \"deviceName\": {}}",
	      "{\"leadWord\": \"\", \"endpointId\": \"\"}"}) {
		const WakeFile f = parseWakeFile(text);
		CHECK(f.leadWord == "computer");
		CHECK(f.endpointId == "default");
		CHECK(f.deviceName.empty());
	}

	// The bridge's file (makeWakeJson + writeWakeJsonAtomic's dump(2)) round-trips.
	const WakeFile f =
		parseWakeFile("{\n  \"deviceName\": \"Microphone (USB Audio) \xE2\x80\x94 2\",\n"
			      "  \"endpointId\": \"{0.0.1.00000000}.{6f0c8b1e-0000-4000-8000-000000000001}\",\n"
			      "  \"leadWord\": \"jarvis\",\n  \"version\": 1\n}\n");
	CHECK(f.leadWord == "jarvis");
	CHECK(f.endpointId == "{0.0.1.00000000}.{6f0c8b1e-0000-4000-8000-000000000001}");
	CHECK(f.deviceName == "Microphone (USB Audio) \xE2\x80\x94 2");

	// A field that is wrong keeps its default; the others are still read.
	const WakeFile partial =
		parseWakeFile("{\"leadWord\": 1, \"endpointId\": \"default\", \"deviceName\": \"Mic\"}");
	CHECK(partial.leadWord == "computer");
	CHECK(partial.deviceName == "Mic");
}

void should_listen_truth_table()
{
	CHECK(shouldListen(false, false));
	CHECK(!shouldListen(true, false));
	CHECK(!shouldListen(false, true));
	CHECK(!shouldListen(true, true));
}

void cooldown_15s()
{
	WakeState s;
	CHECK(s.onHit(0) == HitAction::Launch); // the first hit launches, even at time 0
	CHECK(s.onHit(14999) == HitAction::Ignore);
	CHECK(s.onHit(15000) == HitAction::Launch);
	// The cooldown runs from the launch, not from an ignored hit.
	CHECK(s.onHit(15000 + 14999) == HitAction::Ignore);
	CHECK(s.onHit(15000 + 15000) == HitAction::Launch);

	WakeState t;
	CHECK(t.onHit(1000000) == HitAction::Launch);
	CHECK(t.onHit(1000000 + 14999) == HitAction::Ignore);
	CHECK(t.onHit(1000000 + 15000) == HitAction::Launch);
}

void launch_watch_times_out_once()
{
	const std::int64_t t0 = 500000;

	// Launched, but the app's mutex never appears.
	WakeState s;
	CHECK(s.tick(t0, false) == TickAction::None); // nothing launched yet
	CHECK(s.onHit(t0) == HitAction::Launch);
	s.onLaunchResult(true, t0);
	CHECK(s.tick(t0 + 1000, false) == TickAction::None);
	CHECK(s.tick(t0 + 29999, false) == TickAction::None);
	CHECK(s.tick(t0 + 30000, false) == TickAction::NotifyFailed);
	CHECK(s.tick(t0 + 30001, false) == TickAction::None);
	CHECK(s.tick(t0 + 60000, false) == TickAction::None);
	CHECK(s.tick(t0 + 600000, false) == TickAction::None);

	// The mutex is seen at +5 s: no notice, ever.
	WakeState seen;
	CHECK(seen.onHit(t0) == HitAction::Launch);
	seen.onLaunchResult(true, t0);
	CHECK(seen.tick(t0 + 2000, false) == TickAction::None);
	CHECK(seen.tick(t0 + 5000, true) == TickAction::None);
	CHECK(seen.tick(t0 + 30000, false) == TickAction::None); // the app has since closed: still no notice
	CHECK(seen.tick(t0 + 90000, false) == TickAction::None);

	// The launch itself failed: the notice comes on the next tick, once.
	WakeState failed;
	CHECK(failed.onHit(t0) == HitAction::Launch);
	failed.onLaunchResult(false, t0);
	CHECK(failed.tick(t0 + 1, false) == TickAction::NotifyFailed);
	CHECK(failed.tick(t0 + 2, false) == TickAction::None);
	CHECK(failed.tick(t0 + 30000, false) == TickAction::None);
	CHECK(failed.tick(t0 + 60000, false) == TickAction::None);

	// A second launch after the cooldown starts the watch again from that launch.
	WakeState again;
	CHECK(again.onHit(t0) == HitAction::Launch);
	again.onLaunchResult(true, t0);
	CHECK(again.onHit(t0 + 20000) == HitAction::Launch);
	again.onLaunchResult(true, t0 + 20000);
	CHECK(again.tick(t0 + 30000, false) == TickAction::None);
	CHECK(again.tick(t0 + 49999, false) == TickAction::None);
	CHECK(again.tick(t0 + 50000, false) == TickAction::NotifyFailed);
	CHECK(again.tick(t0 + 50001, false) == TickAction::None);

	// After a notice, listening resumes: the next hit launches and is watched again.
	CHECK(s.onHit(t0 + 700000) == HitAction::Launch);
	s.onLaunchResult(true, t0 + 700000);
	CHECK(s.tick(t0 + 730000, false) == TickAction::NotifyFailed);
}

} // namespace

int main()
{
	const auto v = BpeVocab::load(fixture("bpe.vocab"));
	CHECK(v.has_value() && !v->scores.empty());
	if (v && !v->scores.empty()) {
		std::printf("bpe_matches_text2token\n");
		bpe_matches_text2token(*v);
		std::printf("keywords_four_phrases\n");
		keywords_four_phrases(*v);
		std::printf("unencodable_lead_falls_back\n");
		unencodable_lead_falls_back(*v);
	}
	std::printf("bpe_rejects\n");
	bpe_rejects();
	std::printf("keyword_kinds\n");
	keyword_kinds();
	std::printf("lead_arm_two_stage\n");
	lead_arm_two_stage();
	std::printf("wake_file_lenient\n");
	wake_file_lenient();
	std::printf("should_listen_truth_table\n");
	should_listen_truth_table();
	std::printf("cooldown_15s\n");
	cooldown_15s();
	std::printf("launch_watch_times_out_once\n");
	launch_watch_times_out_once();
	return CHECK_RESULT();
}
