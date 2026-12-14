#include "firstrun/firstrun-rules.hpp"

#include "obs-import-list.h" // certifried/shared

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <set>

namespace cf::firstrun {

namespace {

using json = nlohmann::json;

constexpr std::size_t kMaxJsonBytes = 64 * 1024;
constexpr std::size_t kMaxReasons = 16;
constexpr std::size_t kMaxReasonBytes = 400;
constexpr std::size_t kMaxListItems = 64;
constexpr std::size_t kMaxListItemBytes = 300;
constexpr std::size_t kMaxSummaryLines = 64;
constexpr std::size_t kMaxSummaryLineBytes = 8000; // the manual steps for several plugins are one line
constexpr std::size_t kMaxStateBytes = 1024 * 1024;

// Cut to at most `max` bytes without splitting a UTF-8 sequence.
std::string cutUtf8(const std::string &s, std::size_t max)
{
	if (s.size() <= max) {
		return s;
	}
	std::size_t n = max;
	while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) {
		--n;
	}
	return s.substr(0, n);
}

std::wstring lower(std::wstring_view s)
{
	std::wstring out(s);
	if (!out.empty()) {
		CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
	}
	return out;
}

bool equalsNoCase(std::wstring_view a, std::wstring_view b)
{
	return a.size() == b.size() &&
	       CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) ==
		       CSTR_EQUAL;
}

std::string trim(std::string_view s)
{
	std::size_t a = 0, b = s.size();
	while (a < b && (s[a] == ' ' || s[a] == '\t')) {
		++a;
	}
	while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) {
		--b;
	}
	return std::string(s.substr(a, b - a));
}

bool safeComponent(std::wstring_view name, std::size_t maxLen)
{
	if (name.empty() || name.size() > maxLen || name == L"." || name == L"..") {
		return false;
	}
	for (wchar_t c : name) {
		if (c < 0x20 || c == 0x7F || std::wcschr(L"\\/:*?\"<>|", c)) {
			return false;
		}
	}
	if (name.back() == L'.' || name.back() == L' ') {
		return false;
	}
	// Device names, also with an extension ("nul.txt" opens the device).
	std::wstring stem = lower(name.substr(0, name.find(L'.')));
	while (!stem.empty() && stem.back() == L' ') {
		stem.pop_back();
	}
	static const wchar_t *const devices[] = {L"con", L"prn", L"aux", L"nul"};
	for (const wchar_t *d : devices) {
		if (stem == d) {
			return false;
		}
	}
	if (stem.size() == 4 && (stem.compare(0, 3, L"com") == 0 || stem.compare(0, 3, L"lpt") == 0) &&
	    stem[3] >= L'1' && stem[3] <= L'9') {
		return false;
	}
	return true;
}

bool jsonUint(const json &v, std::uint32_t lo, std::uint32_t hi, std::uint32_t &out)
{
	if (!v.is_number_integer()) {
		return false;
	}
	const auto n = v.get<std::int64_t>();
	if (n < static_cast<std::int64_t>(lo) || n > static_cast<std::int64_t>(hi)) {
		return false;
	}
	out = static_cast<std::uint32_t>(n);
	return true;
}

bool jsonSize(const json &obj, const char *key, std::uint32_t &w, std::uint32_t &h)
{
	const auto it = obj.find(key);
	return it != obj.end() && it->is_array() && it->size() == 2 && jsonUint((*it)[0], 320, 7680, w) &&
	       jsonUint((*it)[1], 240, 4320, h);
}

// A string list field: missing is empty; not an array is an error; non-strings are skipped; capped.
bool stringList(const json &obj, const char *key, std::vector<std::string> &out, std::size_t maxItems,
		std::size_t maxBytes)
{
	out.clear();
	const auto it = obj.find(key);
	if (it == obj.end() || it->is_null()) {
		return true;
	}
	if (!it->is_array()) {
		return false;
	}
	for (const json &v : *it) {
		if (out.size() >= maxItems) {
			break;
		}
		if (v.is_string()) {
			out.push_back(cutUtf8(v.get<std::string>(), maxBytes));
		}
	}
	return true;
}

bool optionalString(const json &obj, const char *key, std::string &out)
{
	const auto it = obj.find(key);
	if (it == obj.end() || it->is_null()) {
		out.clear();
		return true;
	}
	if (!it->is_string()) {
		return false;
	}
	out = cutUtf8(it->get<std::string>(), kMaxListItemBytes);
	return true;
}

std::string joined(const std::vector<std::string> &items)
{
	std::string out;
	for (const std::string &s : items) {
		if (!out.empty()) {
			out += ", ";
		}
		out += s;
	}
	return out;
}

bool allDigits(std::string_view s)
{
	return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

} // namespace

// ---------------------------------------------------------------- the shared list

std::vector<std::string> splitList(std::string_view list)
{
	std::vector<std::string> out;
	std::size_t start = 0;
	while (start <= list.size()) {
		std::size_t bar = list.find('|', start);
		if (bar == std::string_view::npos) {
			bar = list.size();
		}
		if (bar > start) {
			out.emplace_back(list.substr(start, bar - start));
		}
		start = bar + 1;
	}
	return out;
}

std::vector<std::string> obsImportDirs()
{
	return splitList(CF_OBS_IMPORT_DIRS);
}

std::vector<std::string> obsImportFiles()
{
	return splitList(CF_OBS_IMPORT_FILES);
}

std::vector<std::string> browserCacheDirs()
{
	return splitList(CF_BROWSER_CACHE_DIRS);
}

std::wstring robocopyArgs(const std::wstring &src, const std::wstring &dst, const std::vector<std::wstring> &excludeDirs)
{
	std::wstring args = L"\"" + src + L"\" \"" + dst + L"\" /E /XJ /R:0 /W:0 /NP /NFL /NDL /NJH";
	if (!excludeDirs.empty()) {
		args += L" /XD";
		for (const std::wstring &d : excludeDirs) {
			args += L" \"" + d + L"\"";
		}
	}
	return args;
}

// ---------------------------------------------------------------- scripts

bool isScriptPathLine(std::string_view line)
{
	std::string l(line);
	std::transform(l.begin(), l.end(), l.begin(), [](char c) { return (c >= 'A' && c <= 'Z') ? char(c + 32) : c; });
	return l.find("\"path\": \"") != std::string::npos &&
	       (l.find(".lua\"") != std::string::npos || l.find(".py\"") != std::string::npos);
}

ScriptPoint pointScriptsAtCopy(std::string_view text, std::string_view oldPrefix, std::string_view newPrefix)
{
	ScriptPoint r;
	r.text.reserve(text.size());
	std::size_t start = 0;
	while (start < text.size()) {
		std::size_t end = text.find('\n', start);
		end = end == std::string_view::npos ? text.size() : end + 1;
		const std::string_view line = text.substr(start, end - start);
		std::string out;
		int n = 0;
		if (!oldPrefix.empty()) {
			std::size_t pos = 0;
			while (true) {
				const std::size_t hit = line.find(oldPrefix, pos);
				if (hit == std::string_view::npos) {
					break;
				}
				out.append(line.substr(pos, hit - pos));
				out.append(newPrefix);
				pos = hit + oldPrefix.size();
				++n;
			}
			out.append(line.substr(pos));
		} else {
			out.assign(line);
		}
		if (n > 0) {
			r.changed += n;
		} else if (isScriptPathLine(line)) {
			++r.leftAlone;
		}
		r.text += out;
		start = end;
	}
	return r;
}

std::string toUtf8(std::wstring_view s)
{
	if (s.empty()) {
		return std::string();
	}
	const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr,
					  0, nullptr, nullptr);
	if (n <= 0) {
		return std::string();
	}
	std::string out(static_cast<std::size_t>(n), '\0');
	WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr,
			    nullptr);
	return out;
}

std::wstring fromUtf8(std::string_view s)
{
	if (s.empty()) {
		return std::wstring();
	}
	const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
	if (n <= 0) {
		return std::wstring();
	}
	std::wstring out(static_cast<std::size_t>(n), L'\0');
	MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), n);
	return out;
}

std::string toForwardSlashes(const std::wstring &path)
{
	std::wstring p = path;
	std::replace(p.begin(), p.end(), L'\\', L'/');
	return toUtf8(p);
}

std::string scriptsPrefix(const std::wstring &dir)
{
	return "\"" + toForwardSlashes(dir) + "/scripts/";
}

// ---------------------------------------------------------------- plugins

std::vector<std::wstring> dllStems(const std::vector<ListedEntry> &listing)
{
	std::vector<std::wstring> out;
	std::set<std::wstring> seen;
	for (const ListedEntry &e : listing) {
		if (e.directory || e.name.size() <= 4) {
			continue;
		}
		if (!equalsNoCase(std::wstring_view(e.name).substr(e.name.size() - 4), L".dll")) {
			continue;
		}
		const std::wstring stem = e.name.substr(0, e.name.size() - 4);
		if (seen.insert(lower(stem)).second) {
			out.push_back(stem);
		}
	}
	std::sort(out.begin(), out.end(), [](const std::wstring &a, const std::wstring &b) { return lower(a) < lower(b); });
	return out;
}

const std::vector<std::wstring> &knownFirstPartyModules()
{
	static const std::vector<std::wstring> names = {
		L"aja", L"aja-output-ui", L"coreaudio-encoder", L"decklink", L"decklink-captions",
		L"decklink-ouput-ui", L"decklink-output-ui", L"enc-amf", L"frontend-tools", L"image-source",
		L"nv-filters", L"obs-browser", L"obs-ffmpeg", L"obs-filters", L"obs-libfdk",
		L"obs-nvenc", L"obs-outputs", L"obs-qsv11", L"obs-text", L"obs-transitions",
		L"obs-vst", L"obs-webrtc", L"obs-websocket", L"obs-x264", L"rtmp-services",
		L"text-freetype2", L"vlc-video", L"win-capture", L"win-dshow", L"win-mf",
		L"win-wasapi", L"certifried-bridge", L"performance-guard",
	};
	return names;
}

bool safePluginName(std::wstring_view name)
{
	return safeComponent(name, 64);
}

bool safeFolderName(std::wstring_view name)
{
	return safeComponent(name, 255);
}

std::vector<PluginChoice> classifyPlugins(const std::vector<PluginCandidate> &stock,
					  const std::vector<std::wstring> &firstParty,
					  const std::vector<ListedEntry> &target)
{
	std::set<std::wstring> own;
	for (const std::wstring &n : firstParty) {
		own.insert(lower(n));
	}
	for (const std::wstring &n : knownFirstPartyModules()) {
		own.insert(lower(n));
	}
	std::set<std::wstring> there;
	for (const ListedEntry &e : target) {
		there.insert(lower(e.name));
	}
	std::vector<PluginChoice> out;
	std::size_t offered = 0;
	for (const PluginCandidate &c : stock) {
		PluginChoice choice{c.name, PluginVerdict::Offer, c.hasData};
		const std::wstring key = lower(c.name);
		if (!safePluginName(c.name)) {
			choice.verdict = PluginVerdict::BadName;
		} else if (own.count(key)) {
			choice.verdict = PluginVerdict::FirstParty;
		} else if (!c.module) {
			choice.verdict = PluginVerdict::NotAModule;
		} else if (there.count(key)) {
			choice.verdict = PluginVerdict::AlreadyThere;
		} else if (offered >= kMaxPlugins) {
			choice.verdict = PluginVerdict::TooMany;
		} else {
			++offered;
		}
		out.push_back(std::move(choice));
	}
	return out;
}

PluginCopyMode pluginCopyMode(std::size_t offered, bool targetWritable, bool canElevate)
{
	if (offered == 0) {
		return PluginCopyMode::Nothing;
	}
	if (targetWritable) {
		return PluginCopyMode::Copy;
	}
	return canElevate ? PluginCopyMode::Elevate : PluginCopyMode::Manual;
}

PluginCopyMode afterElevatedCopy(ElevatedCopy outcome)
{
	return outcome == ElevatedCopy::Copied ? PluginCopyMode::Nothing : PluginCopyMode::Manual;
}

std::vector<std::string> elevatedCopyLines(ElevatedCopy outcome, const std::vector<std::wstring> &copied,
					   const std::vector<std::wstring> &missing, const std::wstring &stockDir,
					   const std::wstring &target)
{
	std::vector<std::string> out;
	if (!copied.empty()) {
		out.push_back("Copied " + std::to_string(copied.size()) + " plugin(s) to " + toUtf8(target) + ".");
	}
	if (!missing.empty()) {
		out.push_back(outcome == ElevatedCopy::Declined
				      ? "Windows' permission was not given, so these plugins were not copied."
				      : "These plugins could not be copied.");
		out.push_back(manualPluginSteps(missing, stockDir, target, false));
	}
	return out;
}

std::wstring elevatedCopyArgs(const std::wstring &staging, const std::wstring &target)
{
	return L"\"" + staging + L"\" \"" + target + L"\" /E /XJ /R:0 /W:0 /NP /NFL /NDL /NJH /XC /XN /XO";
}

std::wstring pluginBinaryDir(const std::wstring &target, const std::wstring &name, bool portable)
{
	return portable ? target + L"\\" + name : target + L"\\" + name + L"\\bin\\64bit";
}

std::string manualPluginSteps(const std::vector<std::wstring> &names, const std::wstring &stockDir,
			      const std::wstring &target, bool portable)
{
	std::string out;
	if (!portable) {
		out += "Windows only lets an administrator add these, so CertiFried Studio did not copy them. To add them by "
		       "hand, copy each file to its folder (create the folders):\n";
	} else {
		out += "These could not be copied. To add them by hand, copy each file to its folder (create the "
		       "folders):\n";
	}
	for (const std::wstring &n : names) {
		out += "\n- " + toUtf8(stockDir) + "\\obs-plugins\\64bit\\" + toUtf8(n) + ".dll\n  to " +
		       toUtf8(pluginBinaryDir(target, n, portable)) + "\\\n";
		out += "  and the folder " + toUtf8(stockDir) + "\\data\\obs-plugins\\" + toUtf8(n) + " (if it is there)\n  to " +
		       toUtf8(target) + "\\" + toUtf8(n) + "\\data\n";
	}
	return out;
}

// ---------------------------------------------------------------- PE exports

bool peExportsSymbol(const ReadAt &read, std::uint64_t fileSize, std::string_view symbol)
{
	if (!read || symbol.empty() || symbol.size() > 255 || fileSize < 0x40) {
		return false;
	}
	auto rd = [&](std::uint64_t off, void *out, std::size_t n) {
		return off <= fileSize && n <= fileSize - off && read(off, out, n);
	};
	auto u16 = [&](std::uint64_t off, std::uint16_t &v) { return rd(off, &v, 2); };
	auto u32 = [&](std::uint64_t off, std::uint32_t &v) { return rd(off, &v, 4); };

	std::uint16_t mz = 0;
	std::uint32_t peOff = 0, sig = 0;
	if (!u16(0, mz) || mz != 0x5A4D || !u32(0x3C, peOff) || !u32(peOff, sig) || sig != 0x00004550) {
		return false;
	}
	const std::uint64_t coff = std::uint64_t(peOff) + 4;
	std::uint16_t sections = 0, optSize = 0, magic = 0;
	if (!u16(coff + 2, sections) || !u16(coff + 16, optSize) || sections == 0 || sections > 64) {
		return false;
	}
	const std::uint64_t opt = coff + 20;
	if (!u16(opt, magic)) {
		return false;
	}
	std::uint64_t countAt = 0, dirsAt = 0;
	if (magic == 0x20B) {
		countAt = opt + 108;
		dirsAt = opt + 112;
	} else if (magic == 0x10B) {
		countAt = opt + 92;
		dirsAt = opt + 96;
	} else {
		return false;
	}
	std::uint32_t dirCount = 0, exportRva = 0, exportSize = 0;
	if (dirsAt + 8 > opt + optSize || !u32(countAt, dirCount) || dirCount < 1 || !u32(dirsAt, exportRva) ||
	    !u32(dirsAt + 4, exportSize) || exportRva == 0) {
		return false;
	}
	struct Section {
		std::uint32_t va, vsize, raw, rawSize;
	};
	std::vector<Section> table;
	const std::uint64_t secAt = opt + optSize;
	for (std::uint16_t i = 0; i < sections; ++i) {
		Section s{};
		const std::uint64_t at = secAt + std::uint64_t(i) * 40;
		if (!u32(at + 8, s.vsize) || !u32(at + 12, s.va) || !u32(at + 16, s.rawSize) || !u32(at + 20, s.raw)) {
			return false;
		}
		table.push_back(s);
	}
	auto toOffset = [&](std::uint32_t rva, std::uint64_t &off) {
		for (const Section &s : table) {
			const std::uint32_t span = std::max(s.vsize, s.rawSize);
			if (rva >= s.va && std::uint64_t(rva) < std::uint64_t(s.va) + span) {
				const std::uint64_t delta = rva - s.va;
				if (delta >= s.rawSize) {
					return false;
				}
				off = std::uint64_t(s.raw) + delta;
				return off < fileSize;
			}
		}
		return false;
	};
	std::uint64_t ed = 0;
	std::uint32_t nameCount = 0, namesRva = 0;
	if (!toOffset(exportRva, ed) || !u32(ed + 24, nameCount) || !u32(ed + 32, namesRva) || nameCount > 65536) {
		return false;
	}
	std::uint64_t namesAt = 0;
	if (nameCount == 0 || !toOffset(namesRva, namesAt)) {
		return false;
	}
	for (std::uint32_t i = 0; i < nameCount; ++i) {
		std::uint32_t nameRva = 0;
		std::uint64_t nameAt = 0;
		if (!u32(namesAt + std::uint64_t(i) * 4, nameRva) || !toOffset(nameRva, nameAt)) {
			return false;
		}
		char buf[257] = {};
		const std::size_t want = symbol.size() + 1;
		if (!rd(nameAt, buf, want)) {
			continue; // a name that runs past the end of the file cannot be the symbol
		}
		if (std::memcmp(buf, symbol.data(), symbol.size()) == 0 && buf[symbol.size()] == '\0') {
			return true;
		}
	}
	return false;
}

// ---------------------------------------------------------------- ini text

std::optional<std::string> iniValue(std::string_view text, std::string_view section, std::string_view key)
{
	if (text.size() >= 3 && std::memcmp(text.data(), "\xEF\xBB\xBF", 3) == 0) {
		text.remove_prefix(3);
	}
	bool in = false;
	std::size_t start = 0;
	while (start < text.size()) {
		std::size_t end = text.find('\n', start);
		if (end == std::string_view::npos) {
			end = text.size();
		}
		const std::string line = trim(text.substr(start, end - start));
		start = end + 1;
		if (line.empty() || line[0] == ';' || line[0] == '#') {
			continue;
		}
		if (line.front() == '[') {
			in = line.size() >= 2 && line.back() == ']' && std::string_view(line).substr(1, line.size() - 2) == section;
			continue;
		}
		if (!in) {
			continue;
		}
		const std::size_t eq = line.find('=');
		if (eq == std::string::npos) {
			continue;
		}
		if (trim(std::string_view(line).substr(0, eq)) == key) {
			return trim(std::string_view(line).substr(eq + 1));
		}
	}
	return std::nullopt;
}

std::string iniSet(std::string_view text, std::string_view section, std::string_view key, std::string_view value)
{
	std::string bom;
	if (text.size() >= 3 && std::memcmp(text.data(), "\xEF\xBB\xBF", 3) == 0) {
		bom = "\xEF\xBB\xBF";
		text.remove_prefix(3);
	}
	const std::string eol = text.find("\r\n") != std::string_view::npos ? "\r\n" : "\n";
	// Lines without their endings.
	std::vector<std::string> lines;
	std::size_t start = 0;
	while (start < text.size()) {
		std::size_t end = text.find('\n', start);
		if (end == std::string_view::npos) {
			end = text.size();
		}
		std::string line(text.substr(start, end - start));
		if (!line.empty() && line.back() == '\r') {
			line.pop_back();
		}
		lines.push_back(std::move(line));
		start = end + 1;
	}
	const std::string entry = std::string(key) + "=" + std::string(value);
	auto isHeader = [](const std::string &l) {
		const std::string t = trim(l);
		return t.size() >= 2 && t.front() == '[' && t.back() == ']';
	};
	std::size_t sectionAt = lines.size();
	for (std::size_t i = 0; i < lines.size(); ++i) {
		const std::string t = trim(lines[i]);
		if (isHeader(lines[i]) && std::string_view(t).substr(1, t.size() - 2) == section) {
			sectionAt = i;
			break;
		}
	}
	if (sectionAt == lines.size()) {
		while (!lines.empty() && trim(lines.back()).empty()) {
			lines.pop_back();
		}
		if (!lines.empty()) {
			lines.emplace_back();
		}
		lines.push_back("[" + std::string(section) + "]");
		lines.push_back(entry);
	} else {
		std::size_t last = sectionAt; // the section's last non-empty line
		bool done = false;
		for (std::size_t i = sectionAt + 1; i < lines.size() && !isHeader(lines[i]); ++i) {
			const std::string t = trim(lines[i]);
			if (t.empty()) {
				continue;
			}
			last = i;
			const std::size_t eq = t.find('=');
			if (t[0] != ';' && t[0] != '#' && eq != std::string::npos &&
			    trim(std::string_view(t).substr(0, eq)) == key) {
				lines[i] = entry;
				done = true;
				break;
			}
		}
		if (!done) {
			lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(last + 1), entry);
		}
	}
	std::string out = bom;
	for (const std::string &l : lines) {
		out += l;
		out += eol;
	}
	return out;
}

bool advancedOutputMode(std::string_view basicIni)
{
	const auto mode = iniValue(basicIni, "Output", "Mode");
	return mode && _stricmp(mode->c_str(), "Advanced") == 0;
}

std::optional<IniKey> plainMp4RecordingKey(std::string_view basicIni)
{
	const bool adv = advancedOutputMode(basicIni);
	const char *section = adv ? "AdvOut" : "SimpleOutput";
	if (adv) {
		const auto type = iniValue(basicIni, "AdvOut", "RecType");
		if (type && _stricmp(type->c_str(), "Standard") != 0) {
			return std::nullopt;
		}
	}
	auto format = iniValue(basicIni, section, "RecFormat2");
	if (!format) {
		format = iniValue(basicIni, section, "RecFormat");
	}
	if (!format || _stricmp(format->c_str(), "mp4") != 0) {
		return std::nullopt;
	}
	return IniKey{section, "RecFormat2"};
}

std::optional<std::string> currentProfileDir(std::string_view userIni, std::string_view globalIni)
{
	auto dir = iniValue(userIni, "Basic", "ProfileDir");
	if (!dir) {
		dir = iniValue(globalIni, "Basic", "ProfileDir");
	}
	if (!dir || !safeFolderName(fromUtf8(*dir))) {
		return std::nullopt;
	}
	return dir;
}

// ---------------------------------------------------------------- the tier recommendation

std::optional<TierRecommendation> parseRecommendation(std::string_view text)
{
	if (text.size() > kMaxJsonBytes) {
		return std::nullopt;
	}
	const json j = json::parse(text.begin(), text.end(), nullptr, false);
	if (!j.is_object()) {
		return std::nullopt;
	}
	TierRecommendation r;
	std::uint32_t tier = 0;
	const auto t = j.find("tier");
	if (t == j.end() || !jsonUint(*t, 1, 4, tier)) {
		return std::nullopt;
	}
	r.tier = static_cast<int>(tier);
	const auto enc = j.find("encoder");
	if (enc == j.end() || !enc->is_string() || advancedEncoderIds(enc->get<std::string>()).empty()) {
		return std::nullopt;
	}
	r.encoder = enc->get<std::string>();
	if (!jsonSize(j, "canvas", r.canvasW, r.canvasH) || !jsonSize(j, "output", r.outputW, r.outputH)) {
		return std::nullopt;
	}
	const auto fps = j.find("fps");
	if (fps == j.end() || !jsonUint(*fps, 1, 240, r.fps) || (r.fps != 30 && r.fps != 60)) {
		return std::nullopt;
	}
	const auto filter = j.find("downscaleFilter");
	if (filter == j.end() || !filter->is_string() ||
	    (filter->get<std::string>() != "bicubic" && filter->get<std::string>() != "lanczos")) {
		return std::nullopt;
	}
	r.filter = filter->get<std::string>();
	const auto kbps = j.find("bitrateKbps");
	if (kbps == j.end() || !jsonUint(*kbps, 500, 100000, r.bitrateKbps)) {
		return std::nullopt;
	}
	if (!stringList(j, "reasons", r.reasons, kMaxReasons, kMaxReasonBytes)) {
		return std::nullopt;
	}
	return r;
}

const char *simpleEncoderName(std::string_view id)
{
	if (id == "x264") {
		return "x264";
	}
	if (id == "nvenc_h264") {
		return "nvenc";
	}
	if (id == "amf_h264") {
		return "amd";
	}
	if (id == "qsv_h264") {
		return "qsv";
	}
	return nullptr;
}

std::vector<std::string> advancedEncoderIds(std::string_view id)
{
	// The guard's own table (performance-guard core, switchEncoderTarget), plus x264.
	if (id == "x264") {
		return {"obs_x264"};
	}
	if (id == "nvenc_h264") {
		return {"obs_nvenc_h264_tex", "jim_nvenc", "ffmpeg_nvenc"};
	}
	if (id == "amf_h264") {
		return {"h264_texture_amf"};
	}
	if (id == "qsv_h264") {
		return {"obs_qsv11_v2"};
	}
	return {};
}

std::optional<VideoSize> profileCanvas(std::string_view basicIni)
{
	auto number = [&](const char *key) -> std::optional<std::uint32_t> {
		const auto v = iniValue(basicIni, "Video", key);
		if (!v || v->empty() || v->size() > 5) {
			return std::nullopt;
		}
		std::uint32_t n = 0;
		for (const char c : *v) {
			if (c < '0' || c > '9') {
				return std::nullopt;
			}
			n = n * 10 + static_cast<std::uint32_t>(c - '0');
		}
		if (n < 2 || n > 16384) {
			return std::nullopt;
		}
		return n;
	};
	const auto w = number("BaseCX");
	const auto h = number("BaseCY");
	if (!w || !h) {
		return std::nullopt;
	}
	return VideoSize{*w, *h};
}

VideoSize fitInto(VideoSize canvas, VideoSize limit)
{
	if (canvas.w == 0 || canvas.h == 0 || limit.w == 0 || limit.h == 0) {
		return canvas;
	}
	VideoSize out = canvas;
	if (canvas.w > limit.w || canvas.h > limit.h) {
		// The tighter side decides (64-bit products: sizes are at most 16384).
		const std::uint64_t byWidth = static_cast<std::uint64_t>(limit.w) * canvas.h;  // limit.w / canvas.w ...
		const std::uint64_t byHeight = static_cast<std::uint64_t>(limit.h) * canvas.w; // ... vs limit.h / canvas.h
		if (byWidth <= byHeight) {
			out.w = limit.w;
			out.h = static_cast<std::uint32_t>(byWidth / canvas.w);
		} else {
			out.h = limit.h;
			out.w = static_cast<std::uint32_t>(byHeight / canvas.h);
		}
	}
	// Encoders need even sizes.
	out.w = std::max<std::uint32_t>(2, out.w & ~1u);
	out.h = std::max<std::uint32_t>(2, out.h & ~1u);
	return out;
}

TierVideo tierVideo(const TierRecommendation &r, bool keepCanvas, const std::optional<VideoSize> &profile,
		    bool shrinkCanvas)
{
	TierVideo v;
	const VideoSize tierCanvas{r.canvasW, r.canvasH};
	const VideoSize tierOutput{r.outputW, r.outputH};
	if (!keepCanvas || (shrinkCanvas && offerShrinkCanvas(r, keepCanvas, profile))) {
		v.setCanvas = true;
		v.canvas = tierCanvas;
		v.setOutput = true;
		v.output = fitInto(tierOutput, tierCanvas);
		return v;
	}
	if (!profile) {
		return v; // no canvas of its own: OBS sets it (and the output) when it loads the profile
	}
	v.setOutput = true;
	v.output = fitInto(*profile, tierOutput);
	return v;
}

bool offerShrinkCanvas(const TierRecommendation &r, bool keepCanvas, const std::optional<VideoSize> &profile)
{
	return keepCanvas && profile && (profile->w > r.canvasW || profile->h > r.canvasH);
}

std::vector<ConfigChange> tierChanges(const TierRecommendation &r, const TierVideo &video, bool advanced,
				      const std::string &advancedEncoderId)
{
	std::vector<ConfigChange> out;
	if (video.setCanvas) {
		out.push_back({"Video", "BaseCX", std::to_string(video.canvas.w)});
		out.push_back({"Video", "BaseCY", std::to_string(video.canvas.h)});
	}
	if (video.setOutput) {
		out.push_back({"Video", "OutputCX", std::to_string(video.output.w)});
		out.push_back({"Video", "OutputCY", std::to_string(video.output.h)});
		out.push_back({"Video", "ScaleType", r.filter});
	}
	out.push_back({"Video", "FPSType", "0"});
	out.push_back({"Video", "FPSCommon", std::to_string(r.fps)});
	if (!advanced) {
		if (const char *name = simpleEncoderName(r.encoder)) {
			out.push_back({"SimpleOutput", "StreamEncoder", name});
			out.push_back({"SimpleOutput", "VBitrate", std::to_string(r.bitrateKbps)});
		}
	} else if (!advancedEncoderId.empty()) {
		out.push_back({"AdvOut", "Encoder", advancedEncoderId});
	}
	return out;
}

std::optional<std::string> withStreamBitrate(std::string_view text, std::uint32_t kbps)
{
	if (text.size() > kMaxJsonBytes) {
		return std::nullopt;
	}
	json j = json::object();
	if (!trim(text).empty()) {
		j = json::parse(text.begin(), text.end(), nullptr, false);
		if (!j.is_object()) {
			return std::nullopt;
		}
	}
	j["bitrate"] = kbps;
	return j.dump();
}

// ---------------------------------------------------------------- the menu item

WizardMenuItem wizardMenuItem(bool outputsBusy)
{
	if (outputsBusy) {
		return {false, "Run the first-run wizard again\xE2\x80\xA6 (not while live or recording)"};
	}
	return {true, "Run the first-run wizard again\xE2\x80\xA6"};
}

// ---------------------------------------------------------------- backups

std::string backupStamp(const std::tm &t)
{
	char buf[32];
	std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d_%02d%02d%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
		      t.tm_hour, t.tm_min, t.tm_sec);
	return buf;
}

std::string backupName(const std::string &stamp, const std::vector<std::string> &existing)
{
	const std::string base = stamp + "-before-" + kBackupSuffix;
	auto taken = [&](const std::string &n) {
		return std::any_of(existing.begin(), existing.end(),
				   [&](const std::string &e) { return _stricmp(e.c_str(), n.c_str()) == 0; });
	};
	std::string name = base;
	for (int n = 2; taken(name) && n < 1000; ++n) {
		name = base + "-" + std::to_string(n);
	}
	return name;
}

bool isBackupName(std::string_view name)
{
	if (name.size() <= 25 || name.find('\\') != std::string_view::npos || name.find('/') != std::string_view::npos) {
		return false;
	}
	if (name[4] != '-' || name[7] != '-' || name[10] != '_' || name.substr(17, 8) != "-before-") {
		return false;
	}
	return allDigits(name.substr(0, 4)) && allDigits(name.substr(5, 2)) && allDigits(name.substr(8, 2)) &&
	       allDigits(name.substr(11, 6));
}

namespace {

// "", or "-<1 to 9 digits>" (the same-second repeat suffix). The installer's TakeNumber reads 1 to 9 digits too.
bool repeatSuffix(std::string_view s)
{
	return s.empty() || (s.size() >= 2 && s.size() <= 10 && s[0] == '-' && allDigits(s.substr(1)));
}

// <n>.<n>.<n>-cf.<n> (each 1 to 9 digits, as the installer's TakeNumber), then repeatSuffix.
bool versionThenRepeat(std::string_view s)
{
	auto number = [&s]() {
		size_t n = 0;
		while (n < s.size() && s[n] >= '0' && s[n] <= '9') {
			++n;
		}
		if (n == 0 || n > 9) {
			return false;
		}
		s.remove_prefix(n);
		return true;
	};
	auto literal = [&s](std::string_view lit) {
		if (s.substr(0, lit.size()) != lit) {
			return false;
		}
		s.remove_prefix(lit.size());
		return true;
	};
	return number() && literal(".") && number() && literal(".") && number() && literal("-cf.") && number() &&
	       repeatSuffix(s);
}

} // namespace

bool isPrunableBackupName(std::string_view name)
{
	if (!isBackupName(name)) {
		return false;
	}
	const std::string_view what = name.substr(25); // after <stamp>-before-
	const std::string_view firstRun = kBackupSuffix;
	if (what.substr(0, firstRun.size()) == firstRun && repeatSuffix(what.substr(firstRun.size()))) {
		return true;
	}
	return versionThenRepeat(what);
}

std::vector<std::string> backupsToPrune(std::vector<std::string> names, std::size_t keep)
{
	names.erase(std::remove_if(names.begin(), names.end(),
				   [](const std::string &n) { return !isPrunableBackupName(n); }),
		    names.end());
	std::sort(names.begin(), names.end());
	if (names.size() <= keep) {
		return {};
	}
	names.resize(names.size() - keep);
	return names;
}

// ---------------------------------------------------------------- the Studio import reply

std::optional<StudioImport> parseStudioImport(const json &reply)
{
	if (!reply.is_object()) {
		return std::nullopt;
	}
	StudioImport s;
	const auto ran = reply.find("ran");
	if (ran != reply.end() && !ran->is_null()) {
		if (!ran->is_boolean()) {
			return std::nullopt;
		}
		s.ran = ran->get<bool>();
	}
	if (!optionalString(reply, "state", s.state) || !optionalString(reply, "reason", s.reason) ||
	    !optionalString(reply, "summary", s.summary) ||
	    !stringList(reply, "imported", s.imported, kMaxListItems, kMaxListItemBytes) ||
	    !stringList(reply, "skipped", s.skipped, kMaxListItems, kMaxListItemBytes) ||
	    !stringList(reply, "failed", s.failed, kMaxListItems, kMaxListItemBytes) ||
	    !stringList(reply, "notices", s.notices, kMaxListItems, kMaxListItemBytes)) {
		return std::nullopt;
	}
	return s;
}

std::vector<std::string> studioImportLines(const StudioImport &s)
{
	std::vector<std::string> out;
	if (s.state == "none" && s.reason == "no-electron") {
		out.push_back("No earlier CertiFried Studio was found on this PC, so there was nothing to bring over.");
	} else if (s.state == "none" && s.reason == "existing-settings") {
		out.push_back("Studio in this app already has its own settings, so nothing was brought over.");
	} else if (s.state == "none") {
		out.push_back("Nothing was brought over from an earlier CertiFried Studio.");
	} else if (!s.summary.empty()) {
		out.push_back(s.summary + ".");
	} else if (!s.imported.empty()) {
		out.push_back("Brought over from your earlier CertiFried Studio: " + joined(s.imported) + ".");
	} else if (s.state == "done") {
		out.push_back("Your earlier CertiFried Studio settings are already in this app.");
	} else if (s.state == "pending") {
		out.push_back("Part of your earlier CertiFried Studio settings could not be brought over yet. Studio tries "
			      "again at the next start.");
	} else if (s.state == "failed") {
		out.push_back("Studio could not bring over all of your earlier CertiFried Studio settings.");
	} else {
		out.push_back("Studio has not brought anything over from an earlier CertiFried Studio.");
	}
	if (!s.failed.empty() && s.state != "none") {
		out.push_back("Not yet: " + joined(s.failed) + ".");
	}
	for (const std::string &n : s.notices) {
		out.push_back(n);
	}
	return out;
}

// ---------------------------------------------------------------- the next start

namespace {

json recommendationToJson(const TierRecommendation &r)
{
	return json{{"tier", r.tier},
		    {"encoder", r.encoder},
		    {"canvas", {r.canvasW, r.canvasH}},
		    {"output", {r.outputW, r.outputH}},
		    {"fps", r.fps},
		    {"downscaleFilter", r.filter},
		    {"bitrateKbps", r.bitrateKbps},
		    {"reasons", r.reasons}};
}

bool requiredBool(const json &obj, const char *key, bool &out)
{
	const auto it = obj.find(key);
	if (it == obj.end() || !it->is_boolean()) {
		return false;
	}
	out = it->get<bool>();
	return true;
}

// Missing: `out` keeps its default. Present: must be a boolean.
bool optionalBool(const json &obj, const char *key, bool &out)
{
	const auto it = obj.find(key);
	if (it == obj.end()) {
		return true;
	}
	if (!it->is_boolean()) {
		return false;
	}
	out = it->get<bool>();
	return true;
}

} // namespace

std::string nextStartJson(const NextStart &n)
{
	json lines = json::array();
	for (const std::string &l : n.lines) {
		if (lines.size() >= kMaxSummaryLines) {
			break;
		}
		lines.push_back(cutUtf8(l, kMaxSummaryLineBytes));
	}
	json pending = nullptr;
	if (n.pending) {
		pending = json{{"copySettings", n.pending->copySettings},
			       {"applyTier", n.pending->applyTier},
			       {"hybridMp4", n.pending->hybridMp4},
			       {"keepCanvas", n.pending->keepCanvas},
			       {"shrinkCanvas", n.pending->shrinkCanvas},
			       {"recommendation", n.pending->recommendation ? recommendationToJson(*n.pending->recommendation)
									    : json(nullptr)}};
	}
	return json{{"v", 1}, {"pending", pending}, {"browserPending", n.browserPending}, {"lines", lines}}.dump(
		-1, ' ', false, json::error_handler_t::replace);
}

std::optional<NextStart> parseNextStart(std::string_view text)
{
	if (text.size() > kMaxStateBytes) {
		return std::nullopt;
	}
	const json j = json::parse(text.begin(), text.end(), nullptr, false);
	if (!j.is_object()) {
		return std::nullopt;
	}
	const auto v = j.find("v");
	if (v == j.end() || !v->is_number_integer() || v->get<std::int64_t>() != 1) {
		return std::nullopt;
	}
	NextStart n;
	if (!requiredBool(j, "browserPending", n.browserPending) ||
	    !stringList(j, "lines", n.lines, kMaxSummaryLines, kMaxSummaryLineBytes)) {
		return std::nullopt;
	}
	const auto pending = j.find("pending");
	if (pending != j.end() && !pending->is_null()) {
		if (!pending->is_object()) {
			return std::nullopt;
		}
		PendingPlan plan;
		if (!requiredBool(*pending, "copySettings", plan.copySettings) ||
		    !requiredBool(*pending, "applyTier", plan.applyTier) ||
		    !requiredBool(*pending, "hybridMp4", plan.hybridMp4) ||
		    !optionalBool(*pending, "keepCanvas", plan.keepCanvas) ||
		    !optionalBool(*pending, "shrinkCanvas", plan.shrinkCanvas)) {
			return std::nullopt;
		}
		const auto rec = pending->find("recommendation");
		if (rec != pending->end() && !rec->is_null()) {
			plan.recommendation = parseRecommendation(rec->dump());
			if (!plan.recommendation) {
				return std::nullopt;
			}
		}
		if (plan.applyTier && !plan.recommendation) {
			return std::nullopt;
		}
		n.pending = plan;
	}
	return n;
}

WizardMode firstRunWizardMode(bool obsFirstRun, bool setupCopiedObs, bool done)
{
	if (done) {
		return WizardMode::None;
	}
	if (obsFirstRun) {
		return WizardMode::Full;
	}
	return setupCopiedObs ? WizardMode::AfterSetupCopy : WizardMode::None;
}

bool profileKeepsCanvas(WizardMode mode, bool fromMenu, bool copySettings, bool setupCopiedObs)
{
	const bool fresh = mode == WizardMode::Full && !fromMenu && !copySettings && !setupCopiedObs;
	return !fresh;
}

bool planNeedsClose(const PendingPlan &plan)
{
	return plan.copySettings || plan.applyTier || plan.hybridMp4;
}

bool restartAfterFinish(const PendingPlan &plan, std::size_t pluginsCopied)
{
	return planNeedsClose(plan) || pluginsCopied > 0;
}

NextStart dropUnfinishedPlan(NextStart n)
{
	if (!n.pending) {
		return n;
	}
	n.pending.reset();
	n.browserPending = false;
	n.lines.push_back("CertiFried Studio did not close normally after the first-run wizard, so your choices there "
			  "(OBS Studio's settings, the best settings for this PC, the recording format) were not applied "
			  "and nothing was changed. To apply them, use Tools > CertiFried Studio > Run the first-run wizard "
			  "again.");
	return n;
}

} // namespace cf::firstrun
