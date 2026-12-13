#include "plugin-rules.hpp"

#include "path-rules.hpp" // certifried/shared

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <set>

namespace cf::guard {

namespace {

std::string lower(std::string s)
{
	for (char &c : s) {
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return s;
}

std::string trimRight(std::string s)
{
	while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
		s.pop_back();
	}
	return s;
}

// The file name part of a Windows path (after the last '\' or '/').
std::string baseName(const std::string &path)
{
	const size_t at = path.find_last_of("\\/");
	return at == std::string::npos ? path : path.substr(at + 1);
}

// "<6 hex columns> <module>!..." -> module ("" when the line is not a frame).
std::string frameModule(const std::string &line)
{
	size_t pos = 0;
	for (int col = 0; col < 6; ++col) {
		const size_t start = pos;
		while (pos < line.size() && std::isxdigit(static_cast<unsigned char>(line[pos]))) {
			++pos;
		}
		if (pos == start || pos >= line.size() || line[pos] != ' ') {
			return {};
		}
		++pos;
	}
	const size_t bang = line.find('!', pos);
	if (bang == std::string::npos || bang == pos || bang - pos > 260) {
		return {};
	}
	return line.substr(pos, bang - pos);
}

} // namespace

std::wstring normalizePath(const std::wstring &path)
{
	return cf_paths::normalizePath(path);
}

bool isUnderDir(const std::wstring &path, const std::wstring &dir)
{
	return cf_paths::isUnderDir(path, dir);
}

bool moduleIsThirdParty(const std::wstring &binaryPath, const std::wstring &exeDir, const std::wstring &appDir)
{
	const std::wstring full = cf_paths::absoluteFrom(binaryPath, exeDir);
	return full.empty() || !cf_paths::isBundledModule(full, appDir);
}

std::string formatApiVersion(uint32_t version)
{
	if (version == 0) {
		return "unknown";
	}
	return std::to_string((version >> 24) & 0xFF) + "." + std::to_string((version >> 16) & 0xFF) + "." +
	       std::to_string(version & 0xFFFF);
}

std::vector<std::string> newestCrashLogs(std::vector<std::string> names, size_t n)
{
	// "Crash " + "YYYY-MM-DD HH-MM-SS" + ".txt"
	auto ok = [](const std::string &s) {
		if (s.size() != 29 || s.rfind("Crash ", 0) != 0 || s.compare(25, 4, ".txt") != 0) {
			return false;
		}
		for (size_t i = 6; i < 25; ++i) {
			const char c = s[i];
			const bool digit = c >= '0' && c <= '9';
			const bool sepOk = (i == 10 || i == 13 || i == 19 || i == 22) ? c == '-'
										      : (i == 16 ? c == ' ' : digit);
			if (!sepOk) {
				return false;
			}
		}
		return true;
	};
	names.erase(std::remove_if(names.begin(), names.end(), [&](const std::string &s) { return !ok(s); }),
		    names.end());
	std::sort(names.begin(), names.end(), std::greater<std::string>());
	names.erase(std::unique(names.begin(), names.end()), names.end());
	if (names.size() > n) {
		names.resize(n);
	}
	return names;
}

std::vector<std::string> crashLogModules(const std::string &text)
{
	std::vector<std::string> out;
	if (text.rfind("Unhandled exception:", 0) != 0) {
		return out;
	}
	std::set<std::string> seen;
	auto add = [&](std::string name) {
		name = lower(trimRight(name));
		if (name.empty() || name == "<unknown>" || out.size() >= kCrashModulesMax ||
		    !seen.insert(name).second) {
			return;
		}
		out.push_back(name);
	};

	bool inCrashed = false;
	size_t pos = 0;
	while (pos < text.size()) {
		size_t end = text.find('\n', pos);
		if (end == std::string::npos) {
			end = text.size();
		}
		const std::string line = trimRight(text.substr(pos, std::min<size_t>(end - pos, 4096)));
		pos = end + 1;

		if (line == "Loaded modules:") {
			break;
		}
		if (line.rfind("Fault address:", 0) == 0) {
			const size_t open = line.find('(');
			const size_t close = line.rfind(')');
			if (open != std::string::npos && close != std::string::npos && close > open + 1) {
				add(baseName(line.substr(open + 1, close - open - 1)));
			}
			continue;
		}
		if (line.rfind("Thread ", 0) == 0) {
			inCrashed = line.size() >= 9 && line.compare(line.size() - 9, 9, "(Crashed)") == 0;
			continue;
		}
		if (inCrashed) {
			if (line.empty()) {
				inCrashed = false;
				continue;
			}
			const std::string module = frameModule(line);
			if (!module.empty()) {
				add(module);
			}
		}
	}
	return out;
}

GpuPriority gpuPriorityFromLog(const std::string &logText)
{
	if (logText.find(kGpuPrioritySuccessLine) != std::string::npos) {
		return GpuPriority::Success;
	}
	if (logText.find(kGpuPriorityFailedLine) != std::string::npos) {
		return GpuPriority::FailedNoAdmin;
	}
	return GpuPriority::Absent;
}

bool offerElevation(GpuPriority priority, bool renderLagSeen, bool elevated)
{
	return priority == GpuPriority::FailedNoAdmin && renderLagSeen && !elevated;
}

ElevationOffer elevationOffer(GpuPriority priority, bool renderLagSeen, bool elevated, bool splitTokenAdmin,
			      bool outputsBusy, bool installQueued, bool requestPending)
{
	ElevationOffer o;
	o.show = offerElevation(priority, renderLagSeen, elevated);
	if (!o.show) {
		return o;
	}
	if (!splitTokenAdmin) {
		o.note = kElevationNoteOtherAccount;
		return o;
	}
	o.button = true;
	if (outputsBusy) {
		o.note = kElevationNoteBusy;
	} else if (installQueued) {
		o.note = kElevationNoteUpdateQueued;
	}
	o.enabled = !outputsBusy && !installQueued && !requestPending;
	return o;
}

} // namespace cf::guard
