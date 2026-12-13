#include "updater/retire-rules.hpp"

#include <cctype>

namespace cf {

namespace {

constexpr std::size_t kMaxUninstallerPathBytes = 1024;
constexpr std::string_view kUninstallerName = "Uninstall CertiFried Studio.exe";
constexpr std::string_view kDisplayPrefix = "CertiFried Studio ";

bool equalsNoCaseAscii(std::string_view a, std::string_view b)
{
	if (a.size() != b.size()) {
		return false;
	}
	for (std::size_t i = 0; i < a.size(); i++) {
		if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
			return false;
		}
	}
	return true;
}

// One path component between backslashes: not empty, not "." or "..", no trailing space or dot (Windows would drop
// them, so the name shown is not the file opened).
bool goodComponent(std::string_view c)
{
	if (c.empty() || c == "." || c == "..") {
		return false;
	}
	const char last = c.back();
	return last != ' ' && last != '.';
}

} // namespace

const char *retireAnswerName(RetireAnswer a)
{
	switch (a) {
	case RetireAnswer::Kept:
		return "kept";
	case RetireAnswer::Removed:
		return "removed";
	case RetireAnswer::None:
	default:
		return "";
	}
}

RetireAnswer parseRetireAnswer(std::string_view text)
{
	if (text == "kept") {
		return RetireAnswer::Kept;
	}
	if (text == "removed") {
		return RetireAnswer::Removed;
	}
	return RetireAnswer::None;
}

RetireOffer retireOffer(bool runningIsStable, RetireAnswer answer, bool electronInstalled)
{
	if (!runningIsStable) {
		return RetireOffer::HiddenBeta;
	}
	if (answer != RetireAnswer::None) {
		return RetireOffer::HiddenAnswered;
	}
	if (!electronInstalled) {
		return RetireOffer::HiddenNotInstalled;
	}
	return RetireOffer::Show;
}

std::optional<bool> releasedAsStable(const std::vector<ReleaseInfo> &releases, const CfVersion &running)
{
	for (const ReleaseInfo &rel : releases) {
		if (compareVersions(rel.version, running) == 0) {
			return !rel.prerelease;
		}
	}
	return std::nullopt;
}

std::string electronUninstallerPath(std::string_view s)
{
	const std::size_t start = s.find_first_not_of(' ');
	if (start == std::string_view::npos || s[start] != '"') {
		return std::string();
	}
	const std::size_t end = s.find('"', start + 1);
	if (end == std::string_view::npos) {
		return std::string();
	}
	const std::string_view path = s.substr(start + 1, end - start - 1);
	if (path.size() < 4 || path.size() > kMaxUninstallerPathBytes) {
		return std::string();
	}
	// <drive letter>:\ and nothing like \\?\ or \\server\share.
	const unsigned char drive = static_cast<unsigned char>(path[0]);
	if (!std::isalpha(drive) || drive > 0x7f || path[1] != ':' || path[2] != '\\') {
		return std::string();
	}
	for (std::size_t i = 0; i < path.size(); i++) {
		const unsigned char c = static_cast<unsigned char>(path[i]);
		if (c < 0x20 || c == 0x7f || c == '/' || c == '*' || c == '?' || c == '<' || c == '>' || c == '|' ||
		    (c == ':' && i != 1)) {
			return std::string();
		}
	}
	// Every component after the drive.
	std::string_view rest = path.substr(3);
	std::string_view last;
	while (true) {
		const std::size_t slash = rest.find('\\');
		const std::string_view component = rest.substr(0, slash);
		if (!goodComponent(component)) {
			return std::string();
		}
		if (slash == std::string_view::npos) {
			last = component;
			break;
		}
		rest = rest.substr(slash + 1);
	}
	if (!equalsNoCaseAscii(last, kUninstallerName)) {
		return std::string();
	}
	return std::string(path);
}

bool isElectronStudioDisplayName(std::string_view displayName)
{
	if (displayName.size() <= kDisplayPrefix.size() || displayName.substr(0, kDisplayPrefix.size()) != kDisplayPrefix) {
		return false;
	}
	return std::isdigit(static_cast<unsigned char>(displayName[kDisplayPrefix.size()])) != 0;
}

std::vector<std::string> electronUninstallArguments()
{
	return {"/currentuser", "/S"};
}

} // namespace cf
