#include "engine/shell-rules.hpp"

#include <algorithm>
#include <cwctype>
#include <map>

namespace cf {

namespace {

constexpr const char *kOpenRefused =
	"Studio opens only web links (http, https) and files or folders named by their full drive or network path";

bool hasControl(std::wstring_view s)
{
	return std::any_of(s.begin(), s.end(), [](wchar_t c) { return c < 0x20 || (c >= 0x7f && c <= 0x9f); });
}

// Unicode White_Space, plus the zero-width characters and the BOM that look like nothing.
bool isSpace(wchar_t c)
{
	return c <= 0x20 || (c >= 0x7f && c <= 0xa0) || c == 0x1680 || (c >= 0x2000 && c <= 0x200d) || c == 0x2028 ||
	       c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000 || c == 0xfeff;
}

std::wstring baseName(std::wstring_view p)
{
	const auto slash = p.find_last_of(L"\\/");
	return std::wstring(slash == std::wstring_view::npos ? p : p.substr(slash + 1));
}

std::wstring lowered(std::wstring_view s)
{
	std::wstring out(s);
	std::transform(out.begin(), out.end(), out.begin(), [](wchar_t c) { return std::towlower(c); });
	return out;
}

bool startsWithNoCase(std::wstring_view s, std::wstring_view prefix)
{
	return s.size() >= prefix.size() && lowered(s.substr(0, prefix.size())) == prefix;
}

// Lower case, '/' as '\', no "\\?\" prefix.
std::wstring normalPath(std::wstring_view p)
{
	std::wstring s = lowered(p);
	std::replace(s.begin(), s.end(), L'/', L'\\');
	if (s.rfind(L"\\\\?\\", 0) == 0) {
		s.erase(0, 4);
	}
	return s;
}

} // namespace

bool isNetworkPath(std::wstring_view path, bool needFile)
{
	if (path.size() < 5 || path[0] != L'\\' || path[1] != L'\\' || path[2] == L'?' || path[2] == L'.' ||
	    path[2] == L'\\' || path.find(L':') != std::wstring_view::npos) {
		return false;
	}
	const std::size_t serverEnd = path.find(L'\\', 2);
	if (serverEnd == std::wstring_view::npos || serverEnd == 2) {
		return false; // no server name, or no share
	}
	const std::size_t shareEnd = path.find(L'\\', serverEnd + 1);
	const std::size_t shareLen = (shareEnd == std::wstring_view::npos ? path.size() : shareEnd) - serverEnd - 1;
	if (shareLen == 0) {
		return false;
	}
	return !needFile || (shareEnd != std::wstring_view::npos && shareEnd + 1 < path.size());
}

bool isFullDrivePath(std::wstring_view path)
{
	return path.size() >= 3 && ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
	       path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
}

std::string checkOpenTarget(std::wstring_view target)
{
	if (target.empty() || hasControl(target)) {
		return kOpenRefused;
	}
	if (startsWithNoCase(target, L"https://") || startsWithNoCase(target, L"http://")) {
		const bool clean =
			std::none_of(target.begin(), target.end(), [](wchar_t c) { return c == L'"' || isSpace(c); });
		return clean ? std::string() : "A web link must not hold quotes, spaces or control characters";
	}
	if (target.find(L'"') != std::wstring_view::npos) {
		return kOpenRefused;
	}
	return isFullDrivePath(target) || isNetworkPath(target) ? std::string() : kOpenRefused;
}

std::string checkLaunch(std::wstring_view file, const std::vector<std::wstring> &args, std::wstring_view cwd,
			std::wstring_view comSpec)
{
	if (file.empty() || hasControl(file) || file.find(L'"') != std::wstring_view::npos ||
	    !(isFullDrivePath(file) || isNetworkPath(file, true))) {
		return "Studio starts only a program named by its full drive or network path";
	}
	if (file.size() < 4 || lowered(file.substr(file.size() - 4)) != L".exe") {
		return "Studio starts only programs (.exe)";
	}
	const std::wstring name = lowered(baseName(file));
	if (name == L"cmd.exe" || name == L"powershell.exe" || name == L"pwsh.exe" ||
	    (!comSpec.empty() && normalPath(comSpec) == normalPath(file))) {
		return "Studio does not start command shells (cmd, PowerShell) this way";
	}
	if (!cwd.empty() && (hasControl(cwd) || !(isFullDrivePath(cwd) || isNetworkPath(cwd)))) {
		return "The program's folder must be a full drive or network path";
	}
	for (const auto &a : args) {
		if (a.find(L'\0') != std::wstring::npos) {
			return "A program argument holds a NUL character";
		}
	}
	return std::string();
}

std::string checkRunScript(std::wstring_view file, const std::vector<std::wstring> &args, std::wstring_view cwd)
{
	// % (cmd expands %VAR% even inside quotes), a quote (it would end the quoted part), a control character (CR and LF
	// end cmd's command).
	const auto unsafe = [](std::wstring_view s) {
		return hasControl(s) || s.find_first_of(L"%\"") != std::wstring_view::npos;
	};
	// A ':' after the drive would name an alternate data stream (C:\x.txt:s.bat).
	if (file.empty() || unsafe(file) || !isFullDrivePath(file) || file.find(L':', 2) != std::wstring_view::npos) {
		return "Studio runs only a batch file named by its full drive path, without % or quotes in it";
	}
	const std::wstring ext = file.size() >= 4 ? lowered(file.substr(file.size() - 4)) : std::wstring();
	if (ext != L".bat" && ext != L".cmd") {
		return "Studio runs only batch files (.bat, .cmd) this way";
	}
	if (!cwd.empty() && (hasControl(cwd) || !isFullDrivePath(cwd))) {
		return "The batch file's folder must be a full drive path";
	}
	for (const auto &a : args) {
		if (unsafe(a)) {
			return "A batch file argument must not hold %, a quote or a control character";
		}
	}
	return std::string();
}

bool needsCmdQuotes(std::wstring_view arg)
{
	if (arg.empty()) {
		return true;
	}
	return std::any_of(arg.begin(), arg.end(), [](wchar_t c) {
		const bool safe = (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') ||
				  std::wstring_view(L"._-+:/\\@#$*~").find(c) != std::wstring_view::npos;
		return !safe;
	});
}

std::wstring scriptCommandLine(std::wstring_view cmdExe, std::wstring_view file, const std::vector<std::wstring> &args)
{
	std::wstring out = quoteArg(cmdExe);
	out += L" /d /v:off /s /c \"\"";
	out += file;
	out.push_back(L'"');
	for (const auto &a : args) {
		out.push_back(L' ');
		if (!needsCmdQuotes(a)) {
			out += a; // %1 is the argument as typed, as Electron Studio passed it
			continue;
		}
		out.push_back(L'"');
		out += a;
		// Quoted only: backslashes before the closing quote, doubled ("C:\my dir\\" reads back as C:\my dir\ for a
		// program the script passes "%1" to, CommandLineToArgvW; cmd itself treats backslashes as text).
		std::size_t trailing = 0;
		while (trailing < a.size() && a[a.size() - 1 - trailing] == L'\\') {
			++trailing;
		}
		out.append(trailing, L'\\');
		out.push_back(L'"');
	}
	out.push_back(L'"');
	return out;
}

std::wstring quoteArg(std::wstring_view arg)
{
	if (arg.empty()) {
		return L"\"\"";
	}
	if (arg.find_first_of(L" \t\n\v\"") == std::wstring_view::npos) {
		return std::wstring(arg);
	}
	std::wstring out = L"\"";
	std::size_t backslashes = 0;
	for (wchar_t c : arg) {
		if (c == L'\\') {
			++backslashes;
			continue;
		}
		if (c == L'"') {
			out.append(backslashes * 2 + 1, L'\\');
		} else {
			out.append(backslashes, L'\\');
		}
		backslashes = 0;
		out.push_back(c);
	}
	out.append(backslashes * 2, L'\\'); // before the closing quote
	out.push_back(L'"');
	return out;
}

std::wstring commandLine(std::wstring_view file, const std::vector<std::wstring> &args)
{
	std::wstring out = quoteArg(file);
	for (const auto &a : args) {
		out.push_back(L' ');
		out += quoteArg(a);
	}
	return out;
}

std::string shellOpenError(long long seCode, unsigned long lastError)
{
	static const std::map<long long, const char *> kTexts{
		{0, "Windows is out of memory"},
		{2, "The file or folder was not found"},
		{3, "The file or folder was not found"},
		{5, "Access was denied"},
		{8, "Windows is out of memory"},
		{11, "The program could not be loaded"},
		{26, "The file is in use"},
		{27, "No program is set to open this kind of file"},
		{28, "The program did not answer in time"},
		{29, "The program did not answer"},
		{30, "The program is busy"},
		{31, "No program is set to open this kind of file"},
		{32, "The program could not be loaded"},
	};
	static const std::map<unsigned long, long long> kWinToSe{
		{2, 2}, {3, 3}, {5, 5}, {8, 8}, {14, 8}, {32, 26}, {193, 11}, {1155, 31}, {1156, 29}, {1157, 32}};
	if (seCode > 0 && seCode <= 32) {
		const auto it = kTexts.find(seCode);
		if (it != kTexts.end()) {
			return it->second;
		}
	}
	const auto se = kWinToSe.find(lastError);
	if (se != kWinToSe.end()) {
		return kTexts.at(se->second);
	}
	const long long shown = lastError ? static_cast<long long>(lastError) : seCode;
	return shown ? "Windows could not open it (error " + std::to_string(shown) + ")"
		     : std::string("Windows could not open it (error unknown)");
}

std::vector<std::uint32_t> engineHelpersToEnd(const std::vector<ProcessEntry> &processes, std::uint32_t enginePid,
					      std::uint64_t engineCreated, std::uint64_t engineExited,
					      const std::vector<std::wstring> &roots)
{
	std::vector<std::uint32_t> out;
	if (enginePid == 0 || engineExited == 0 || engineExited <= engineCreated) {
		return out;
	}
	std::vector<std::wstring> prefixes;
	for (const auto &r : roots) {
		std::wstring p = normalPath(r);
		if (p.empty()) {
			continue;
		}
		if (p.back() != L'\\') {
			p.push_back(L'\\');
		}
		if (isFullDrivePath(p)) {
			prefixes.push_back(p);
		}
	}
	for (const auto &proc : processes) {
		if (proc.pid == 0 || proc.pid == enginePid || proc.parentPid != enginePid ||
		    proc.created <= engineCreated || proc.created >= engineExited) {
			continue;
		}
		const std::wstring image = normalPath(proc.image);
		if (image.empty() || image.find(L"\\..\\") != std::wstring::npos ||
		    image.find(L"\\.\\") != std::wstring::npos) {
			continue;
		}
		const bool inside = std::any_of(prefixes.begin(), prefixes.end(), [&image](const std::wstring &p) {
			return image.size() > p.size() && image.compare(0, p.size(), p) == 0;
		});
		if (inside) {
			out.push_back(proc.pid);
		}
	}
	return out;
}

} // namespace cf
