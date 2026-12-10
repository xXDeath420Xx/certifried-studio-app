#include "releases.hpp"

#include <nlohmann/json.hpp>

#include <cctype>

namespace cf {

namespace {

using nlohmann::json;

std::string stringField(const json &obj, const char *key)
{
	auto it = obj.find(key);
	if (it == obj.end() || !it->is_string()) {
		return {};
	}
	return it->get<std::string>();
}

bool boolField(const json &obj, const char *key)
{
	auto it = obj.find(key);
	return it != obj.end() && it->is_boolean() && it->get<bool>();
}

// "sha256:<64 hex>" -> lowercase hex; anything else -> "".
std::string sha256FromDigest(const std::string &digest)
{
	static const std::string prefix = "sha256:";
	if (digest.size() != prefix.size() + 64 || digest.compare(0, prefix.size(), prefix) != 0) {
		return {};
	}

	std::string hex = digest.substr(prefix.size());
	for (char &c : hex) {
		if (!std::isxdigit(static_cast<unsigned char>(c))) {
			return {};
		}
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return hex;
}

} // namespace

std::string installerAssetName(const CfVersion &v)
{
	return "CertiFried-Studio-" + formatVersion(v) + "-Setup.exe";
}

std::vector<ReleaseInfo> parseReleases(const std::string &githubJson)
{
	std::vector<ReleaseInfo> out;

	const json root = json::parse(githubJson, nullptr, /*allow_exceptions=*/false);
	if (!root.is_array()) {
		return out;
	}

	for (const json &rel : root) {
		if (!rel.is_object() || boolField(rel, "draft")) {
			continue;
		}

		const auto version = parseVersion(stringField(rel, "tag_name"));
		if (!version) {
			continue;
		}

		ReleaseInfo info{*version, boolField(rel, "prerelease"), std::nullopt};
		const std::string wanted = installerAssetName(*version);

		auto assets = rel.find("assets");
		if (assets != rel.end() && assets->is_array()) {
			for (const json &asset : *assets) {
				if (!asset.is_object() || stringField(asset, "name") != wanted) {
					continue;
				}
				info.installer = ReleaseAsset{wanted, stringField(asset, "browser_download_url"),
							      sha256FromDigest(stringField(asset, "digest"))};
				break;
			}
		}

		out.push_back(std::move(info));
	}

	return out;
}

std::optional<ReleaseInfo> pickUpdate(const std::vector<ReleaseInfo> &releases, const CfVersion &current,
				      Channel channel)
{
	std::optional<ReleaseInfo> best;

	for (const ReleaseInfo &rel : releases) {
		if (channel == Channel::Stable && rel.prerelease) {
			continue;
		}
		// Review Focus 1: never offer anything we could not verify.
		if (!rel.installer || rel.installer->sha256.empty() || rel.installer->url.empty()) {
			continue;
		}
		if (compareVersions(rel.version, current) <= 0) {
			continue;
		}
		if (!best || compareVersions(rel.version, best->version) > 0) {
			best = rel;
		}
	}

	return best;
}

bool pendingAllowed(bool prerelease, Channel channel)
{
	return !prerelease || channel == Channel::Beta;
}

} // namespace cf
