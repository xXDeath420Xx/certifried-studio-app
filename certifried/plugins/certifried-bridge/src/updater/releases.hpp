#pragma once

// Reads GitHub's /repos/{repo}/releases JSON and picks the update to install.
// Pure logic, no libobs.

#include "version.hpp"

#include <optional>
#include <string>
#include <vector>

namespace cf {

enum class Channel { Stable, Beta };

struct ReleaseAsset {
	std::string name, url, sha256; // sha256 is lowercase hex, empty if there's no digest
};

struct ReleaseInfo {
	CfVersion version;
	bool prerelease;
	std::optional<ReleaseAsset> installer;
};

// Installer asset name for a version: CertiFried-Studio-<version>-Setup.exe.
std::string installerAssetName(const CfVersion &v);

// Uses tag_name, prerelease and the asset named CertiFried-Studio-<version>-Setup.exe with its
// digest ("sha256:<hex>"). Skips drafts and unparseable tags. Malformed JSON gives an empty list.
std::vector<ReleaseInfo> parseReleases(const std::string &githubJson);

// The newest release that is greater than current and allowed by the channel (Stable means
// !prerelease). Releases without an installer or with an empty sha256 are ignored.
std::optional<ReleaseInfo> pickUpdate(const std::vector<ReleaseInfo> &releases, const CfVersion &current,
				      Channel channel);

// Whether a downloaded installer may be kept and installed: a prerelease only on the Beta channel.
bool pendingAllowed(bool prerelease, Channel channel);

} // namespace cf
