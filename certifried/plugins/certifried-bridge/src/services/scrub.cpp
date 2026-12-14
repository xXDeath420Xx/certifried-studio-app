#include "services/scrub.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <set>
#include <unordered_map>

namespace cf {

namespace {

// ---------------------------------------------------------------- byte-level helpers (ASCII)

bool isAlnum(unsigned char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool isAlpha(unsigned char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

char lowerAscii(char c)
{
	return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

// Case-insensitive (ASCII) match of lit at text[at].
bool iAt(const std::string &text, size_t at, const char *lit)
{
	const size_t n = std::strlen(lit);
	if (at + n > text.size()) {
		return false;
	}
	for (size_t i = 0; i < n; ++i) {
		if (lowerAscii(text[at + i]) != lit[i]) {
			return false;
		}
	}
	return true;
}

// A character that may be part of a key name or touches one (so "hotkey" is not "key").
bool isNameByte(unsigned char c)
{
	return isAlnum(c) || c == '_' || c == '-';
}

// Where an unquoted value ends.
bool isValueEnd(unsigned char c)
{
	return c <= ' ' || c == '&' || c == ',' || c == ';' || c == '"' || c == '\'' || c == ')' || c == ']' ||
	       c == '}' || c == '<' || c == '>' || c == '|' || c == '#' || c == 0x7F;
}

// Where an rtmp URL's key ends.
bool isUrlEnd(unsigned char c)
{
	return c <= ' ' || c == '"' || c == '\'' || c == '<' || c == '>' || c == ',' || c == ')' || c == ']' ||
	       c == '}' || c == '|' || c == '?' || c == '&' || c == 0x7F;
}

struct Edit {
	size_t begin, end;
	const char *with;
};

// Applies non-overlapping edits (sorted here; an edit that overlaps an earlier one is dropped).
std::string applyEdits(const std::string &text, std::vector<Edit> edits)
{
	if (edits.empty()) {
		return text;
	}
	std::sort(edits.begin(), edits.end(), [](const Edit &a, const Edit &b) { return a.begin < b.begin; });
	std::string out;
	out.reserve(text.size());
	size_t at = 0;
	for (const Edit &e : edits) {
		if (e.begin < at || e.end <= e.begin || e.end > text.size()) {
			continue;
		}
		out.append(text, at, e.begin - at);
		out += e.with;
		at = e.end;
	}
	out.append(text, at, std::string::npos);
	return out;
}

// The value at begin is an earlier "[removed]" (an unquoted scan stops at its ']').
bool alreadyRemoved(const std::string &text, size_t begin, size_t)
{
	return text.compare(begin, std::strlen(kScrubRemoved), kScrubRemoved) == 0;
}

// ---------------------------------------------------------------- literal secrets

std::string jsonEscaped(const std::string &s)
{
	std::string out;
	for (unsigned char c : s) {
		if (c == '"' || c == '\\') {
			out += '\\';
			out += static_cast<char>(c);
		} else if (c == '/') {
			out += c; // JSON may or may not escape '/'; the raw form covers it
		} else if (c < 0x20) {
			char buf[8];
			std::snprintf(buf, sizeof(buf), "\\u%04x", c);
			out += buf;
		} else {
			out += static_cast<char>(c);
		}
	}
	return out;
}

std::string urlEncoded(const std::string &s, bool upper)
{
	std::string out;
	for (unsigned char c : s) {
		if (isAlnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			out += static_cast<char>(c);
		} else {
			char buf[4];
			std::snprintf(buf, sizeof(buf), upper ? "%%%02X" : "%%%02x", c);
			out += buf;
		}
	}
	return out;
}

std::string replaceAll(const std::string &text, const std::string &needle, const char *with)
{
	if (needle.empty() || text.find(needle) == std::string::npos) {
		return text;
	}
	std::string out;
	size_t at = 0;
	for (size_t hit = text.find(needle); hit != std::string::npos; hit = text.find(needle, at)) {
		out.append(text, at, hit - at);
		out += with;
		at = hit + needle.size();
	}
	out.append(text, at, std::string::npos);
	return out;
}

std::string scrubLiterals(const std::string &text, const std::vector<std::string> &secrets)
{
	std::set<std::string> forms;
	size_t used = 0;
	for (const std::string &s : secrets) {
		if (s.size() < kMinSecretLength || s.size() > kMaxSecretLength || used++ >= kMaxSecrets) {
			continue;
		}
		for (const std::string &f : {s, jsonEscaped(s), urlEncoded(s, true), urlEncoded(s, false)}) {
			if (f.size() >= kMinSecretLength) {
				forms.insert(f);
			}
		}
	}
	std::vector<std::string> sorted(forms.begin(), forms.end());
	std::sort(sorted.begin(), sorted.end(),
		  [](const std::string &a, const std::string &b) { return a.size() > b.size(); });
	std::string out = text;
	for (const std::string &f : sorted) {
		out = replaceAll(out, f, kScrubRemoved);
	}
	return out;
}

// ---------------------------------------------------------------- user:password@ in URLs

std::string scrubUserinfo(const std::string &text)
{
	std::vector<Edit> edits;
	for (size_t p = text.find("://"); p != std::string::npos; p = text.find("://", p + 3)) {
		if (p == 0 || !isAlpha(static_cast<unsigned char>(text[p - 1]))) {
			continue;
		}
		size_t end = p + 3;
		size_t at = std::string::npos;
		while (end < text.size() && end - p < 2048) {
			const unsigned char c = static_cast<unsigned char>(text[end]);
			if (c == '/' || c == '?' || c == '#' || c <= ' ' || c == '"' || c == '\'' || c == '<' ||
			    c == '>') {
				break;
			}
			if (c == '@') {
				at = end;
			}
			++end;
		}
		if (at != std::string::npos && at > p + 3 && !alreadyRemoved(text, p + 3, at)) {
			edits.push_back({p + 3, at, kScrubRemoved});
		}
	}
	return applyEdits(text, std::move(edits));
}

// ---------------------------------------------------------------- rtmp(s)://host/app/<key>

std::string scrubRtmp(const std::string &text)
{
	std::vector<Edit> edits;
	for (size_t i = 0; i + 7 <= text.size(); ++i) {
		if (lowerAscii(text[i]) != 'r' || (i > 0 && isAlnum(static_cast<unsigned char>(text[i - 1])))) {
			continue;
		}
		size_t p = 0;
		if (iAt(text, i, "rtmp://")) {
			p = i + 7;
		} else if (iAt(text, i, "rtmps://")) {
			p = i + 8;
		} else {
			continue;
		}
		// host
		while (p < text.size() && text[p] != '/' && !isUrlEnd(static_cast<unsigned char>(text[p]))) {
			++p;
		}
		if (p >= text.size() || text[p] != '/') {
			i = p;
			continue;
		}
		++p;
		// app
		while (p < text.size() && text[p] != '/' && !isUrlEnd(static_cast<unsigned char>(text[p]))) {
			++p;
		}
		if (p >= text.size() || text[p] != '/') {
			i = p;
			continue;
		}
		++p;
		size_t end = p;
		while (end < text.size() && !isUrlEnd(static_cast<unsigned char>(text[end]))) {
			++end;
		}
		if (end > p && !alreadyRemoved(text, p, end)) {
			edits.push_back({p, end, kScrubRemoved});
		}
		i = end;
	}
	return applyEdits(text, std::move(edits));
}

// ---------------------------------------------------------------- key=value, "key": "value"

// Key names compared without case, '_' and '-' (final review m3): accessToken, access_token and access-token are one
// name. `name` is already lower-cased.
std::string normalKeyName(const std::string &name)
{
	std::string out;
	out.reserve(name.size());
	for (const char c : name) {
		if (c != '_' && c != '-') {
			out += c;
		}
	}
	return out;
}

bool endsWith(const std::string &s, const char *suffix)
{
	const size_t n = std::strlen(suffix);
	return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

// Normalised names (normalKeyName).
const std::set<std::string> &secretKeys()
{
	static const std::set<std::string> keys = {
		"key",       "streamkey",   "password",     "passwd",       "pwd",           "serverpassword",
		"passphrase", "streamid",   "token",        "accesstoken",  "refreshtoken",  "idtoken",
		"bearertoken", "authtoken", "oauthtoken",   "clientsecret", "secret",        "apikey",
		"xapikey",   "authorization", "proxyauthorization", "cookie", "setcookie"};
	return keys;
}

// Final review m3: also any name that ends in token, secret, password or apikey (clientSecret, refreshToken,
// twitchAccessToken, obsPassword, youtubeApiKey). `name` is lower-cased.
bool isSecretKey(const std::string &name)
{
	const std::string k = normalKeyName(name);
	if (secretKeys().count(k)) {
		return true;
	}
	for (const char *suffix : {"token", "secret", "password", "apikey"}) {
		if (endsWith(k, suffix)) {
			return true;
		}
	}
	return false;
}

bool valueToLineEnd(const std::string &name)
{
	const std::string k = normalKeyName(name);
	return k == "authorization" || k == "proxyauthorization" || k == "cookie" || k == "setcookie";
}

std::string scrubKeyValues(const std::string &text)
{
	std::vector<Edit> edits;
	const size_t n = text.size();
	size_t i = 0;
	while (i < n) {
		const unsigned char c = static_cast<unsigned char>(text[i]);
		if (!isAlpha(c) || (i > 0 && isNameByte(static_cast<unsigned char>(text[i - 1])))) {
			++i;
			continue;
		}
		size_t j = i;
		while (j < n && j - i <= 40 && isNameByte(static_cast<unsigned char>(text[j]))) {
			++j;
		}
		std::string name = text.substr(i, j - i);
		std::transform(name.begin(), name.end(), name.begin(), lowerAscii);
		if (!isSecretKey(name)) {
			i = j;
			continue;
		}
		size_t k = j;
		if (k + 1 < n && text[k] == '\\' && (text[k + 1] == '"' || text[k + 1] == '\'')) {
			k += 2;
		} else if (k < n && (text[k] == '"' || text[k] == '\'')) {
			++k;
		}
		const size_t beforeSep = k;
		while (k < n && (text[k] == ' ' || text[k] == '\t')) {
			++k;
		}
		if (k >= n || (text[k] != '=' && text[k] != ':') ||
		    (k + 1 < n && text[k] == ':' && text[k + 1] == ':')) {
			i = j;
			continue;
		}
		// Spaces after ':' (JSON, headers) or after a spaced " = " (ini); not after a bare "key=", where a space
		// means the value is empty ("password= token=...").
		const bool skipSpaces = text[k] == ':' || k > beforeSep;
		++k;
		while (skipSpaces && k < n && (text[k] == ' ' || text[k] == '\t')) {
			++k;
		}
		size_t vs = k, ve = k;
		if (k + 1 < n && text[k] == '\\' && (text[k + 1] == '"' || text[k + 1] == '\'')) {
			const char q[3] = {'\\', text[k + 1], '\0'};
			vs = k + 2;
			ve = text.find(q, vs);
			const size_t eol = text.find_first_of("\r\n", vs);
			if (ve == std::string::npos || (eol != std::string::npos && eol < ve)) {
				ve = eol == std::string::npos ? n : eol;
			}
		} else if (k < n && (text[k] == '"' || text[k] == '\'')) {
			const char q = text[k];
			vs = k + 1;
			ve = vs;
			while (ve < n && text[ve] != q && text[ve] != '\r' && text[ve] != '\n') {
				ve += (text[ve] == '\\' && ve + 1 < n) ? 2 : 1;
			}
			ve = std::min(ve, n);
		} else if (valueToLineEnd(name)) {
			while (ve < n && text[ve] != '\r' && text[ve] != '\n') {
				++ve;
			}
		} else {
			while (ve < n && !isValueEnd(static_cast<unsigned char>(text[ve]))) {
				++ve;
			}
		}
		if (ve > vs && !alreadyRemoved(text, vs, ve)) {
			edits.push_back({vs, ve, kScrubRemoved});
		}
		i = std::max(ve, j);
	}
	return applyEdits(text, std::move(edits));
}

// ---------------------------------------------------------------- oauth:, Bearer, OAuth

bool isTokenByte(unsigned char c)
{
	return isAlnum(c) || c == '-' || c == '.' || c == '_' || c == '~' || c == '+' || c == '/' || c == '=';
}

std::string scrubPrefixed(const std::string &text)
{
	std::vector<Edit> edits;
	const size_t n = text.size();
	for (size_t i = 0; i < n; ++i) {
		const unsigned char c = static_cast<unsigned char>(lowerAscii(text[i]));
		if ((c != 'o' && c != 'b') || (i > 0 && isAlnum(static_cast<unsigned char>(text[i - 1])))) {
			continue;
		}
		size_t p = 0;
		bool alnumOnly = false;
		if (iAt(text, i, "oauth:")) {
			p = i + 6;
			alnumOnly = true;
		} else if (iAt(text, i, "bearer ") || iAt(text, i, "bearer\t")) {
			p = i + 7;
		} else if (iAt(text, i, "oauth ") || iAt(text, i, "oauth\t")) {
			p = i + 6;
		} else {
			continue;
		}
		while (!alnumOnly && p < n && (text[p] == ' ' || text[p] == '\t')) {
			++p;
		}
		size_t end = p;
		while (end < n && (alnumOnly ? isAlnum(static_cast<unsigned char>(text[end]))
					     : isTokenByte(static_cast<unsigned char>(text[end])))) {
			++end;
		}
		if (end - p >= 8 && !alreadyRemoved(text, p, end)) {
			edits.push_back({p, end, kScrubRemoved});
			i = end;
		}
	}
	return applyEdits(text, std::move(edits));
}

// ---------------------------------------------------------------- stream key shapes

std::string scrubShapes(const std::string &text)
{
	std::vector<Edit> edits;
	const size_t n = text.size();
	auto alnumRun = [&](size_t p) {
		size_t e = p;
		while (e < n && isAlnum(static_cast<unsigned char>(text[e]))) {
			++e;
		}
		return e;
	};
	for (size_t i = 0; i < n; ++i) {
		const unsigned char prev = i > 0 ? static_cast<unsigned char>(text[i - 1]) : ' ';
		// Twitch: live_<digits>_<16+ letters/digits>
		if (text[i] == 'l' && !isAlnum(prev) && prev != '_' && text.compare(i, 5, "live_") == 0) {
			size_t p = i + 5;
			const size_t d = p;
			while (p < n && text[p] >= '0' && text[p] <= '9') {
				++p;
			}
			if (p - d >= 3 && p < n && text[p] == '_') {
				const size_t e = alnumRun(p + 1);
				if (e - (p + 1) >= 16 &&
				    (e >= n || (!isAlnum(static_cast<unsigned char>(text[e])) && text[e] != '_'))) {
					edits.push_back({i, e, kScrubRemoved});
					i = e;
					continue;
				}
			}
		}
		// Kick (and other services' secret keys): sk_<20+ of letters, digits, '_' and '-'>
		if (text[i] == 's' && !isAlnum(prev) && prev != '_' && text.compare(i, 3, "sk_") == 0) {
			size_t e = i + 3;
			while (e < n && isNameByte(static_cast<unsigned char>(text[e]))) {
				++e;
			}
			if (e - (i + 3) >= 20) {
				edits.push_back({i, e, kScrubRemoved});
				i = e;
				continue;
			}
		}
		// YouTube: xxxx-xxxx-xxxx-xxxx-xxxx
		if (isAlnum(static_cast<unsigned char>(text[i])) && !isAlnum(prev) && prev != '-' && i + 24 <= n) {
			bool ok = true;
			for (size_t g = 0; g < 5 && ok; ++g) {
				for (size_t k = 0; k < 4 && ok; ++k) {
					ok = isAlnum(static_cast<unsigned char>(text[i + g * 5 + k]));
				}
				if (ok && g < 4) {
					ok = text[i + g * 5 + 4] == '-';
				}
			}
			if (ok && (i + 24 == n ||
				   (!isAlnum(static_cast<unsigned char>(text[i + 24])) && text[i + 24] != '-'))) {
				edits.push_back({i, i + 24, kScrubRemoved});
				i += 23;
				continue;
			}
		}
	}
	return applyEdits(text, std::move(edits));
}

// ---------------------------------------------------------------- words (UTF-16, Windows case mapping)

// The text as UTF-16 with, for each unit, the byte offset it starts at (off.size() == w.size() + 1). An invalid byte is
// U+FFFD spanning that one byte, so offsets map back exactly and no other byte ever changes.
struct Wide {
	std::wstring w;
	std::vector<size_t> off;
};

Wide decode(const std::string &s)
{
	Wide out;
	out.w.reserve(s.size());
	out.off.reserve(s.size() + 1);
	size_t i = 0;
	const size_t n = s.size();
	while (i < n) {
		const unsigned char c = static_cast<unsigned char>(s[i]);
		uint32_t cp = 0xFFFD;
		size_t len = 1;
		auto cont = [&](size_t k) {
			return i + k < n && (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80;
		};
		if (c < 0x80) {
			cp = c;
		} else if (c >= 0xC2 && c <= 0xDF && cont(1)) {
			cp = ((c & 0x1Fu) << 6) | (s[i + 1] & 0x3Fu);
			len = 2;
		} else if (c >= 0xE0 && c <= 0xEF && cont(1) && cont(2)) {
			const uint32_t v = ((c & 0x0Fu) << 12) | ((s[i + 1] & 0x3Fu) << 6) | (s[i + 2] & 0x3Fu);
			if (v >= 0x800 && (v < 0xD800 || v > 0xDFFF)) {
				cp = v;
				len = 3;
			}
		} else if (c >= 0xF0 && c <= 0xF4 && cont(1) && cont(2) && cont(3)) {
			const uint32_t v = ((c & 0x07u) << 18) | ((s[i + 1] & 0x3Fu) << 12) |
					   ((s[i + 2] & 0x3Fu) << 6) | (s[i + 3] & 0x3Fu);
			if (v >= 0x10000 && v <= 0x10FFFF) {
				cp = v;
				len = 4;
			}
		}
		if (cp >= 0x10000) {
			const uint32_t v = cp - 0x10000;
			out.w += static_cast<wchar_t>(0xD800 + (v >> 10));
			out.off.push_back(i);
			out.w += static_cast<wchar_t>(0xDC00 + (v & 0x3FF));
			out.off.push_back(i);
		} else {
			out.w += static_cast<wchar_t>(cp);
			out.off.push_back(i);
		}
		i += len;
	}
	out.off.push_back(n);
	return out;
}

// Lower case, unit for unit (the result has the same length, so positions stay valid).
std::wstring lowerWide(const std::wstring &w)
{
	if (w.empty()) {
		return w;
	}
	std::wstring out(w.size(), L'\0');
	const int got = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, w.data(), static_cast<int>(w.size()),
				      out.data(), static_cast<int>(out.size()), nullptr, nullptr, 0);
	if (got == static_cast<int>(w.size())) {
		return out;
	}
	out = w;
	for (wchar_t &c : out) {
		wchar_t lc = c;
		if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, &c, 1, &lc, 1, nullptr, nullptr, 0) == 1) {
			c = lc;
		}
	}
	return out;
}

// A letter, digit, '_', combining mark, or half of a surrogate pair (characters outside the BMP count as letters).
bool isWordUnit(wchar_t c)
{
	if (c == L'_' || (c >= 0xD800 && c <= 0xDFFF)) {
		return true;
	}
	if (c < 0x80) {
		return isAlnum(static_cast<unsigned char>(c));
	}
	WORD t1 = 0, t3 = 0;
	if (GetStringTypeW(CT_CTYPE1, &c, 1, &t1) && (t1 & (C1_ALPHA | C1_DIGIT))) {
		return true;
	}
	return GetStringTypeW(CT_CTYPE3, &c, 1, &t3) && (t3 & C3_NONSPACING);
}

std::wstring trimWide(const std::wstring &s)
{
	size_t b = 0, e = s.size();
	while (b < e && (iswspace(s[b]) || s[b] == 0xA0 || s[b] == 0x3000)) {
		++b;
	}
	while (e > b && (iswspace(s[e - 1]) || s[e - 1] == 0xA0 || s[e - 1] == 0x3000)) {
		--e;
	}
	return s.substr(b, e - b);
}

// Replaces needles (lower-cased UTF-16) in text, case-insensitively; boundaryBefore/After: the neighbouring character
// must not be a word character.
std::string replaceWide(const std::string &text, std::vector<std::wstring> needles, const char *with,
			bool boundaryBefore, bool boundaryAfter)
{
	needles.erase(std::remove_if(needles.begin(), needles.end(), [](const std::wstring &s) { return s.empty(); }),
		      needles.end());
	if (needles.empty() || text.empty()) {
		return text;
	}
	std::sort(needles.begin(), needles.end(),
		  [](const std::wstring &a, const std::wstring &b) { return a.size() > b.size(); });
	std::unordered_map<wchar_t, std::vector<size_t>> byFirst;
	for (size_t k = 0; k < needles.size(); ++k) {
		byFirst[needles[k][0]].push_back(k);
	}
	const Wide wide = decode(text);
	const std::wstring lower = lowerWide(wide.w);
	const size_t n = lower.size();
	std::vector<Edit> edits;
	for (size_t i = 0; i < n;) {
		const auto it = byFirst.find(lower[i]);
		bool matched = false;
		if (it != byFirst.end() && (!boundaryBefore || i == 0 || !isWordUnit(wide.w[i - 1]))) {
			for (size_t k : it->second) {
				const std::wstring &needle = needles[k];
				const size_t len = needle.size();
				if (i + len > n || lower.compare(i, len, needle) != 0) {
					continue;
				}
				if (boundaryAfter && i + len < n && isWordUnit(wide.w[i + len])) {
					continue;
				}
				edits.push_back({wide.off[i], wide.off[i + len], with});
				i += len;
				matched = true;
				break;
			}
		}
		if (!matched) {
			++i;
		}
	}
	return applyEdits(text, std::move(edits));
}

std::string scrubWords(const std::string &text, const std::vector<std::string> &words)
{
	std::vector<std::wstring> needles;
	for (const std::string &word : words) {
		if (needles.size() >= kMaxPrivacyWords) {
			break;
		}
		if (word.empty() || word.size() > kMaxPrivacyWordBytes) {
			continue;
		}
		const std::wstring trimmed = trimWide(decode(word).w);
		if (!trimmed.empty()) {
			needles.push_back(lowerWide(trimmed));
		}
	}
	return replaceWide(text, std::move(needles), kScrubPrivate, true, true);
}

} // namespace

std::string scrub(const std::string &text, const std::vector<std::string> &secrets,
		  const std::vector<std::string> &privacyWords)
{
	std::string out = scrubLiterals(text, secrets);
	out = scrubUserinfo(out);
	out = scrubRtmp(out);
	out = scrubKeyValues(out);
	out = scrubPrefixed(out);
	out = scrubShapes(out);
	return scrubWords(out, privacyWords);
}

std::string scrubProfilePath(const std::string &text, const std::string &profileDirUtf8)
{
	std::string dir = profileDirUtf8;
	while (!dir.empty() && (dir.back() == '\\' || dir.back() == '/')) {
		dir.pop_back();
	}
	if (dir.size() < 4) {
		return text;
	}
	std::string slashes = dir, doubled;
	std::replace(slashes.begin(), slashes.end(), '\\', '/');
	for (char c : dir) {
		doubled += c;
		if (c == '\\') {
			doubled += '\\';
		}
	}
	std::vector<std::wstring> needles;
	for (const std::string &v : {dir, slashes, doubled}) {
		needles.push_back(lowerWide(decode(v).w));
	}
	return replaceWide(text, std::move(needles), "%USERPROFILE%", false, true);
}

} // namespace cf
