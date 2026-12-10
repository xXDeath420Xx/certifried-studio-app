#pragma once

// CertiFried version numbers: <major>.<minor>.<patch>-cf.<n>, e.g. 33.0.3-cf.4.
// Pure logic, no libobs or Qt.

#include <optional>
#include <string>
#include <string_view>

namespace cf {

struct CfVersion {
	int major, minor, patch, cf;
};

// Accepts ^v?(\d+)\.(\d+)\.(\d+)-cf\.(\d+)$ and nothing else.
std::optional<CfVersion> parseVersion(std::string_view s);

// <0, 0 or >0, comparing major, minor, patch, then cf.
int compareVersions(const CfVersion &a, const CfVersion &b);

// "33.0.3-cf.4" (no leading "v").
std::string formatVersion(const CfVersion &v);

} // namespace cf
