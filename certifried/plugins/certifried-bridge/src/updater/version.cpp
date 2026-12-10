#include "version.hpp"

namespace cf {

namespace {

// Reads one run of ASCII digits at s[pos]. At most 9 digits, so the value fits an int and an
// overlong number is rejected instead of wrapping.
bool readNumber(std::string_view s, size_t &pos, int &out)
{
	const size_t start = pos;
	long long value = 0;
	while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
		if (pos - start >= 9) {
			return false;
		}
		value = value * 10 + (s[pos] - '0');
		++pos;
	}
	if (pos == start) {
		return false;
	}
	out = static_cast<int>(value);
	return true;
}

bool readLiteral(std::string_view s, size_t &pos, std::string_view literal)
{
	if (s.substr(pos, literal.size()) != literal) {
		return false;
	}
	pos += literal.size();
	return true;
}

} // namespace

std::optional<CfVersion> parseVersion(std::string_view s)
{
	CfVersion v{};
	size_t pos = 0;
	if (!s.empty() && s[0] == 'v') {
		pos = 1;
	}

	if (!readNumber(s, pos, v.major) || !readLiteral(s, pos, ".") || !readNumber(s, pos, v.minor) ||
	    !readLiteral(s, pos, ".") || !readNumber(s, pos, v.patch) || !readLiteral(s, pos, "-cf.") ||
	    !readNumber(s, pos, v.cf) || pos != s.size()) {
		return std::nullopt;
	}

	return v;
}

int compareVersions(const CfVersion &a, const CfVersion &b)
{
	if (a.major != b.major) {
		return a.major < b.major ? -1 : 1;
	}
	if (a.minor != b.minor) {
		return a.minor < b.minor ? -1 : 1;
	}
	if (a.patch != b.patch) {
		return a.patch < b.patch ? -1 : 1;
	}
	if (a.cf != b.cf) {
		return a.cf < b.cf ? -1 : 1;
	}
	return 0;
}

std::string formatVersion(const CfVersion &v)
{
	return std::to_string(v.major) + "." + std::to_string(v.minor) + "." + std::to_string(v.patch) + "-cf." +
	       std::to_string(v.cf);
}

} // namespace cf
