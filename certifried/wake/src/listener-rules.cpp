#include "listener-rules.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <unordered_set>

namespace cfwake {

namespace {

// A whole-string float ("0.25"), finite; nullopt for anything else.
std::optional<float> parseFloat(const std::string &text)
{
	if (text.empty() || text.size() > 32) {
		return std::nullopt;
	}
	char *end = nullptr;
	const float v = std::strtof(text.c_str(), &end);
	if (end != text.c_str() + text.size() || !std::isfinite(v)) {
		return std::nullopt;
	}
	return v;
}

// UTF-16 units of one UTF-8 sequence that starts with `lead`.
std::size_t unitsOf(unsigned char lead)
{
	return lead >= 0xF0 ? 2 : 1;
}

std::size_t utf16Units(const std::string &s)
{
	std::size_t n = 0;
	for (unsigned char c : s) {
		if ((c & 0xC0) != 0x80) {
			n += unitsOf(c);
		}
	}
	return n;
}

// The longest prefix of `s` (whole characters only) of at most `maxUnits` UTF-16 units.
std::string cutToUnits(const std::string &s, std::size_t maxUnits)
{
	std::size_t units = 0;
	std::size_t i = 0;
	while (i < s.size()) {
		const unsigned char c = static_cast<unsigned char>(s[i]);
		std::size_t len = 1;
		if (c >= 0xF0) {
			len = 4;
		} else if (c >= 0xE0) {
			len = 3;
		} else if (c >= 0xC0) {
			len = 2;
		}
		if (units + unitsOf(c) > maxUnits || i + len > s.size()) {
			break;
		}
		units += unitsOf(c);
		i += len;
	}
	return s.substr(0, i);
}

std::vector<std::string> splitWords(const std::string &line)
{
	std::vector<std::string> words;
	std::istringstream in(line);
	std::string w;
	while (in >> w) {
		words.push_back(w);
	}
	return words;
}

} // namespace

Options parseOptions(const std::vector<std::string> &args)
{
	Options o;
	bool sawFile = false, sawModel = false, sawThreshold = false, sawScore = false;
	bool sawLeadThreshold = false, sawTailThreshold = false, sawWindow = false;
	auto fail = [&o](std::string why) {
		o.error = std::move(why);
		return o;
	};
	for (std::size_t i = 0; i < args.size(); ++i) {
		const std::string &a = args[i];
		if (a == "--dry-run") {
			if (o.dryRun) {
				return fail("--dry-run is given twice");
			}
			o.dryRun = true;
			continue;
		}
		if (a == "--verbose") {
			if (o.verbose) {
				return fail("--verbose is given twice");
			}
			o.verbose = true;
			continue;
		}
		const bool takesValue = a == "--file" || a == "--model" || a == "--lead" || a == "--threshold" ||
					a == "--lead-threshold" || a == "--tail-threshold" || a == "--window" ||
					a == "--score";
		if (!takesValue) {
			return fail("unknown argument: " + a);
		}
		if (i + 1 >= args.size() || args[i + 1].empty()) {
			return fail(a + " needs a value");
		}
		const std::string &value = args[++i];
		if (a == "--file") {
			if (sawFile) {
				return fail("--file is given twice");
			}
			sawFile = true;
			o.mode = RunMode::File;
			o.file = value;
		} else if (a == "--model") {
			if (sawModel) {
				return fail("--model is given twice");
			}
			sawModel = true;
			o.modelDir = value;
		} else if (a == "--lead") {
			if (o.lead) {
				return fail("--lead is given twice");
			}
			o.lead = value;
		} else if (a == "--threshold") {
			const auto v = parseFloat(value);
			if (sawThreshold || !v || *v <= 0.0f || *v >= 1.0f) {
				return fail("--threshold needs one number between 0 and 1 (not included), got " +
					    value);
			}
			sawThreshold = true;
			o.threshold = *v;
		} else if (a == "--lead-threshold" || a == "--tail-threshold") {
			const bool lead = a == "--lead-threshold";
			const auto v = parseFloat(value);
			if ((lead ? sawLeadThreshold : sawTailThreshold) || !v || *v <= 0.0f || *v >= 1.0f) {
				return fail(a + " needs one number between 0 and 1 (not included), got " + value);
			}
			(lead ? sawLeadThreshold : sawTailThreshold) = true;
			(lead ? o.leadThreshold : o.tailThreshold) = *v;
		} else if (a == "--window") {
			const auto v = parseFloat(value);
			if (sawWindow || !v || *v <= 0.0f || *v > 10.0f) {
				return fail("--window needs a number of seconds above 0, at most 10, got " + value);
			}
			sawWindow = true;
			o.windowMs = static_cast<std::int64_t>(std::lround(*v * 1000.0f));
		} else {
			const auto v = parseFloat(value);
			if (sawScore || !v || *v <= 0.0f || *v > 10.0f) {
				return fail("--score needs one number above 0, at most 10, got " + value);
			}
			sawScore = true;
			o.score = *v;
		}
	}
	if (o.mode == RunMode::File && o.dryRun) {
		return fail("--dry-run is for listening; --file never starts anything");
	}
	if (o.mode != RunMode::File && o.verbose) {
		return fail("--verbose is for --file");
	}
	return o;
}

std::string tooltipText(const std::string &leadUsed, const std::string &micName, bool fellBack)
{
	const std::string base = "Listening for '" + leadUsed + ", open the Studio'";
	const std::string note = fellBack ? " (using \"computer\")" : "";
	const std::string micLabel = " \xE2\x80\x94 mic: "; // " — mic: "
	if (!micName.empty()) {
		const std::string whole = base + micLabel + micName + note;
		if (utf16Units(whole) <= kTooltipMaxUnits) {
			return whole;
		}
		const std::size_t fixed = utf16Units(base) + utf16Units(micLabel) + utf16Units(note) + 1; // + "…"
		if (fixed + 1 <= kTooltipMaxUnits) {
			const std::string mic = cutToUnits(micName, kTooltipMaxUnits - fixed);
			if (!mic.empty()) {
				return base + micLabel + mic + "\xE2\x80\xA6" + note;
			}
		}
	}
	return cutToUnits(base + note, kTooltipMaxUnits);
}

std::string hitLine(double seconds, const std::string &keyword)
{
	char buf[48];
	std::snprintf(buf, sizeof(buf), "hit %.2f ", seconds);
	return buf + keyword;
}

bool keywordsUseOnlyTokens(const std::string &keywords, const std::string &tokensTxt)
{
	std::unordered_set<std::string> tokens;
	{
		std::istringstream in(tokensTxt);
		std::string line;
		while (std::getline(in, line)) {
			const auto words = splitWords(line);
			if (!words.empty()) {
				tokens.insert(words.front());
			}
		}
	}
	if (tokens.empty() || keywords.empty()) {
		return false;
	}
	std::istringstream in(keywords);
	std::string line;
	while (std::getline(in, line)) {
		int pieces = 0;
		for (const std::string &w : splitWords(line)) {
			if (w[0] == ':' || w[0] == '#' || w[0] == '@') {
				continue; // boost, threshold, alias (sherpa-onnx's options)
			}
			if (tokens.count(w) == 0) {
				return false;
			}
			++pieces;
		}
		if (pieces == 0) {
			return false;
		}
	}
	return true;
}

} // namespace cfwake
