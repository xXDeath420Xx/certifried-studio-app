#include "wake-core.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iterator>
#include <system_error>

namespace cfwake {

namespace {

// U+2581, sentencepiece's word-start mark.
constexpr std::string_view kWordStart = "\xE2\x96\x81";
constexpr std::uintmax_t kMaxVocabBytes = 4 * 1024 * 1024;

bool isSpace(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

std::vector<std::string> splitWords(std::string_view text)
{
	std::vector<std::string> words;
	std::size_t i = 0;
	while (i < text.size()) {
		while (i < text.size() && isSpace(text[i])) {
			++i;
		}
		const std::size_t begin = i;
		while (i < text.size() && !isSpace(text[i])) {
			++i;
		}
		if (i > begin) {
			words.emplace_back(text.substr(begin, i - begin));
		}
	}
	return words;
}

std::string joinWords(const std::vector<std::string> &words, char sep)
{
	std::string out;
	for (const auto &w : words) {
		if (!out.empty()) {
			out += sep;
		}
		out += w;
	}
	return out;
}

// The byte offset where each UTF-8 character starts, plus the end; nullopt when `s` is not well-formed UTF-8.
std::optional<std::vector<std::size_t>> charStarts(std::string_view s)
{
	std::vector<std::size_t> starts;
	std::size_t i = 0;
	while (i < s.size()) {
		starts.push_back(i);
		const auto b = static_cast<unsigned char>(s[i]);
		std::size_t len = 0;
		std::uint32_t cp = 0;
		if (b < 0x80) {
			len = 1;
			cp = b;
		} else if ((b & 0xE0) == 0xC0) {
			len = 2;
			cp = b & 0x1F;
		} else if ((b & 0xF0) == 0xE0) {
			len = 3;
			cp = b & 0x0F;
		} else if ((b & 0xF8) == 0xF0) {
			len = 4;
			cp = b & 0x07;
		} else {
			return std::nullopt;
		}
		if (i + len > s.size()) {
			return std::nullopt;
		}
		for (std::size_t k = 1; k < len; ++k) {
			const auto c = static_cast<unsigned char>(s[i + k]);
			if ((c & 0xC0) != 0x80) {
				return std::nullopt;
			}
			cp = (cp << 6) | (c & 0x3F);
		}
		// Overlong forms, surrogates and values past U+10FFFF are not UTF-8.
		static constexpr std::uint32_t kMinForLen[] = {0, 0, 0x80, 0x800, 0x10000};
		if (cp < kMinForLen[len] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
			return std::nullopt;
		}
		i += len;
	}
	starts.push_back(s.size());
	return starts;
}

bool isControlPiece(std::string_view piece)
{
	return piece.size() > 2 && piece.front() == '<' && piece.back() == '>';
}

// One word, without white space: "▁" + word through sentencepiece's unigram Viterbi. Like sentencepiece, positions
// are visited left to right, path scores are float sums, and a later candidate replaces the best one only when it
// scores strictly higher, so exact ties split the way text2token splits them.
std::optional<std::vector<std::string>> encodeWord(const BpeVocab &v, const std::string &word)
{
	const std::string s = std::string(kWordStart) + word;
	const auto starts = charStarts(s);
	if (!starts) {
		return std::nullopt;
	}
	const std::size_t n = starts->size() - 1; // characters
	for (std::size_t c = 0; c < n; ++c) {
		// Every single character must be a piece, so there is always a path.
		if (!v.scores.count(s.substr((*starts)[c], (*starts)[c + 1] - (*starts)[c]))) {
			return std::nullopt;
		}
	}

	std::vector<float> best(n + 1, 0.0f);
	std::vector<bool> reached(n + 1, false);
	std::vector<std::size_t> from(n + 1, 0);
	reached[0] = true;
	for (std::size_t start = 0; start < n; ++start) {
		if (!reached[start]) {
			continue;
		}
		const std::size_t last = std::min(n, start + v.maxPieceChars);
		for (std::size_t end = start + 1; end <= last; ++end) {
			const auto it = v.scores.find(s.substr((*starts)[start], (*starts)[end] - (*starts)[start]));
			if (it == v.scores.end()) {
				continue;
			}
			const float candidate = best[start] + it->second;
			if (!reached[end] || candidate > best[end]) {
				best[end] = candidate;
				from[end] = start;
				reached[end] = true;
			}
		}
	}

	std::vector<std::string> pieces;
	for (std::size_t end = n; end > 0; end = from[end]) {
		const std::size_t start = from[end];
		pieces.push_back(s.substr((*starts)[start], (*starts)[end] - (*starts)[start]));
	}
	return std::vector<std::string>(pieces.rbegin(), pieces.rend());
}

std::string upperAscii(std::string s)
{
	for (char &c : s) {
		if (c >= 'a' && c <= 'z') {
			c = static_cast<char>(c - 'a' + 'A');
		}
	}
	return s;
}

std::string formatThreshold(float threshold)
{
	char buf[32];
	const auto r = std::to_chars(buf, buf + sizeof(buf), threshold);
	return r.ec == std::errc() ? std::string(buf, r.ptr) : std::string("0.25");
}

struct Lines {
	std::string full;   // 4 Full lines
	std::string staged; // 1 Lead line, 4 Tail lines
};

// The keyword lines (wake-core.hpp) for a lead word already split into words; nullopt when any part cannot be encoded.
std::optional<Lines> keywordLines(const BpeVocab &v, const std::vector<std::string> &leadWords,
				  const KeywordThresholds &t)
{
	const auto lead = bpeEncode(v, upperAscii(joinWords(leadWords, ' ')));
	if (!lead) {
		return std::nullopt;
	}
	const std::string leadPieces = joinWords(*lead, ' ');
	const std::string alias = joinWords(leadWords, '_');
	std::vector<std::string> full, tails;
	for (const char *tail : kPhraseTails) {
		const auto tailPieces = bpeEncode(v, upperAscii(tail));
		if (!tailPieces) {
			return std::nullopt;
		}
		const std::string pieces = joinWords(*tailPieces, ' ');
		const std::string tailAlias = joinWords(splitWords(tail), '_');
		full.push_back(leadPieces + ' ' + pieces + " #" + formatThreshold(t.full) + " @" + alias + '_' +
			       tailAlias);
		tails.push_back(pieces + " #" + formatThreshold(t.tail) + " @" + kTailAliasPrefix + tailAlias);
	}
	std::vector<std::string> staged{leadPieces + " #" + formatThreshold(t.lead) + " @" + kLeadAliasPrefix + alias};
	staged.insert(staged.end(), tails.begin(), tails.end());
	return Lines{joinWords(full, '\n'), joinWords(staged, '\n')};
}

bool startsWith(const std::string &s, const char *prefix)
{
	const std::string p(prefix);
	return s.size() > p.size() && s.compare(0, p.size(), p) == 0;
}

std::string stringField(const nlohmann::json &j, const char *key, const std::string &fallback)
{
	const auto it = j.find(key);
	if (it == j.end() || !it->is_string() || it->get_ref<const std::string &>().empty()) {
		return fallback;
	}
	return it->get<std::string>();
}

} // namespace

std::optional<BpeVocab> BpeVocab::parse(std::string_view text)
{
	if (text.substr(0, 3) == "\xEF\xBB\xBF") {
		text.remove_prefix(3);
	}
	BpeVocab v;
	std::size_t pos = 0;
	while (pos < text.size()) {
		std::size_t eol = text.find('\n', pos);
		if (eol == std::string_view::npos) {
			eol = text.size();
		}
		std::string_view line = text.substr(pos, eol - pos);
		pos = eol + 1;
		if (!line.empty() && line.back() == '\r') {
			line.remove_suffix(1);
		}
		if (line.empty()) {
			continue;
		}
		const std::size_t tab = line.find('\t');
		if (tab == std::string_view::npos || tab == 0) {
			return std::nullopt;
		}
		const std::string_view piece = line.substr(0, tab);
		const std::string_view number = line.substr(tab + 1);
		float score = 0.0f;
		const auto r = std::from_chars(number.data(), number.data() + number.size(), score);
		if (r.ec != std::errc() || r.ptr != number.data() + number.size()) {
			return std::nullopt;
		}
		if (isControlPiece(piece)) {
			continue;
		}
		const auto starts = charStarts(piece);
		if (!starts || !v.scores.emplace(std::string(piece), score).second) {
			return std::nullopt;
		}
		v.maxPieceChars = std::max(v.maxPieceChars, starts->size() - 1);
	}
	if (v.scores.empty()) {
		return std::nullopt;
	}
	return v;
}

std::optional<BpeVocab> BpeVocab::load(const std::filesystem::path &bpeVocab)
{
	try {
		std::error_code ec;
		const auto size = std::filesystem::file_size(bpeVocab, ec);
		if (ec || size > kMaxVocabBytes) {
			return std::nullopt;
		}
		std::ifstream in(bpeVocab, std::ios::binary);
		if (!in) {
			return std::nullopt;
		}
		const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		if (in.bad()) {
			return std::nullopt;
		}
		return parse(text);
	} catch (...) {
		return std::nullopt;
	}
}

std::optional<std::vector<std::string>> bpeEncode(const BpeVocab &v, const std::string &word)
{
	const auto words = splitWords(word);
	if (words.empty()) {
		return std::nullopt;
	}
	std::vector<std::string> pieces;
	for (const auto &w : words) {
		auto wordPieces = encodeWord(v, w);
		if (!wordPieces) {
			return std::nullopt;
		}
		pieces.insert(pieces.end(), wordPieces->begin(), wordPieces->end());
	}
	return pieces;
}

Keywords buildKeywords(const BpeVocab &v, const std::string &leadWord, const KeywordThresholds &thresholds)
{
	const auto words = splitWords(leadWord);
	const std::string lead = joinWords(words, ' ');
	const auto starts = charStarts(lead);
	if (!words.empty() && words.size() <= kMaxLeadWords && starts && starts->size() - 1 <= kMaxLeadChars) {
		if (auto l = keywordLines(v, words, thresholds)) {
			return {std::move(l->full), std::move(l->staged), lead, false};
		}
	}
	auto fallback = keywordLines(v, {kDefaultLeadWord}, thresholds);
	if (!fallback) {
		return {std::string(), std::string(), kDefaultLeadWord, true};
	}
	return {std::move(fallback->full), std::move(fallback->staged), kDefaultLeadWord, true};
}

Keywords buildKeywords(const BpeVocab &v, const std::string &leadWord, float threshold)
{
	return buildKeywords(v, leadWord, KeywordThresholds{threshold, threshold, threshold});
}

KeywordKind keywordKind(const std::string &alias)
{
	if (startsWith(alias, kLeadAliasPrefix)) {
		return KeywordKind::Lead;
	}
	if (startsWith(alias, kTailAliasPrefix)) {
		return KeywordKind::Tail;
	}
	if (alias.empty() || alias.find('.') != std::string::npos) {
		return KeywordKind::Unknown;
	}
	return KeywordKind::Full;
}

std::optional<std::string> LeadArm::onKeyword(const std::string &alias, std::int64_t nowMs)
{
	auto fire = [&](std::string phrase) -> std::optional<std::string> {
		armedAtMs_.reset();
		if (firedAtMs_ && nowMs >= *firedAtMs_ && nowMs - *firedAtMs_ < kSamePhraseMs) {
			return std::nullopt; // the other stage's hit of the same phrase
		}
		firedAtMs_ = nowMs;
		return phrase;
	};
	switch (keywordKind(alias)) {
	case KeywordKind::Full:
		return fire(alias);
	case KeywordKind::Lead:
		armedAtMs_ = nowMs;
		leadAlias_ = alias.substr(std::string(kLeadAliasPrefix).size());
		return std::nullopt;
	case KeywordKind::Tail: {
		if (!armedAtMs_ || nowMs < *armedAtMs_ || nowMs - *armedAtMs_ > windowMs_) {
			return std::nullopt;
		}
		return fire(leadAlias_ + '_' + alias.substr(std::string(kTailAliasPrefix).size()));
	}
	case KeywordKind::Unknown:
		break;
	}
	return std::nullopt;
}

WakeFile parseWakeFile(const std::string &json)
{
	WakeFile f;
	try {
		const auto j = nlohmann::json::parse(json, nullptr, false);
		if (!j.is_object()) {
			return f;
		}
		f.leadWord = stringField(j, "leadWord", f.leadWord);
		f.endpointId = stringField(j, "endpointId", f.endpointId);
		f.deviceName = stringField(j, "deviceName", f.deviceName);
	} catch (...) {
		return WakeFile{};
	}
	return f;
}

bool shouldListen(bool appMutex, bool electronMutex)
{
	return !appMutex && !electronMutex;
}

HitAction WakeState::onHit(std::int64_t nowMs)
{
	if (lastLaunchMs_ && nowMs - *lastLaunchMs_ < kCooldownMs) {
		return HitAction::Ignore;
	}
	lastLaunchMs_ = nowMs;
	return HitAction::Launch;
}

void WakeState::onLaunchResult(bool ok, std::int64_t nowMs)
{
	if (ok) {
		watchSinceMs_ = nowMs;
		failedLaunch_ = false;
	} else {
		watchSinceMs_.reset();
		failedLaunch_ = true;
	}
}

TickAction WakeState::tick(std::int64_t nowMs, bool appMutexSeen)
{
	if (failedLaunch_) {
		failedLaunch_ = false;
		return TickAction::NotifyFailed;
	}
	if (!watchSinceMs_) {
		return TickAction::None;
	}
	if (appMutexSeen) {
		watchSinceMs_.reset();
		return TickAction::None;
	}
	if (nowMs - *watchSinceMs_ >= kLaunchWatchMs) {
		watchSinceMs_.reset();
		return TickAction::NotifyFailed;
	}
	return TickAction::None;
}

} // namespace cfwake
