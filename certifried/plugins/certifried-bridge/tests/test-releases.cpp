#include "check.hpp"
#include "updater/releases.hpp"

#include <fstream>
#include <sstream>
#include <string>

using cf::Channel;
using cf::parseReleases;
using cf::parseVersion;
using cf::pickUpdate;

static std::string readFixture(const char *name)
{
	std::ifstream in(std::string(CF_TEST_FIXTURE_DIR) + "/" + name, std::ios::binary);
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

static bool isVersion(const std::optional<cf::ReleaseInfo> &r, const char *v)
{
	return r && cf::compareVersions(r->version, *parseVersion(v)) == 0;
}

int main()
{
	const std::string json = readFixture("releases.json");
	CHECK(!json.empty());

	// Fixture: cf.5 stable, cf.7 prerelease, cf.6 stable whose asset has no digest, cf.9 draft.
	const auto releases = parseReleases(json);
	CHECK(releases.size() == 3); // the draft is skipped
	for (const auto &r : releases) {
		CHECK(r.version.cf != 9);
	}

	// Review Focus 1: the digest-less cf.6 is parsed but carries no sha256 ...
	bool sawSix = false;
	for (const auto &r : releases) {
		if (r.version.cf == 6) {
			sawSix = true;
			CHECK(r.installer.has_value());
			CHECK(r.installer && r.installer->sha256.empty());
		}
	}
	CHECK(sawSix);

	// ... so Stable from cf.4 picks cf.5, never cf.6.
	const auto stableFrom4 = pickUpdate(releases, *parseVersion("33.0.3-cf.4"), Channel::Stable);
	CHECK(isVersion(stableFrom4, "33.0.3-cf.5"));
	CHECK(stableFrom4 && stableFrom4->installer &&
	      stableFrom4->installer->name == "CertiFried-Studio-33.0.3-cf.5-Setup.exe");
	CHECK(stableFrom4 && stableFrom4->installer &&
	      stableFrom4->installer->url ==
		      "https://github.com/xXDeath420Xx/certifried-studio-app/releases/download/v33.0.3-cf.5/"
		      "CertiFried-Studio-33.0.3-cf.5-Setup.exe");
	// The digest is normalised to lowercase hex.
	CHECK(stableFrom4 && stableFrom4->installer &&
	      stableFrom4->installer->sha256 == "5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a");

	// Beta from cf.4 picks the prerelease cf.7.
	CHECK(isVersion(pickUpdate(releases, *parseVersion("33.0.3-cf.4"), Channel::Beta), "33.0.3-cf.7"));

	// Stable from cf.5 picks nothing (cf.6 has no digest, cf.7 is a prerelease).
	CHECK(!pickUpdate(releases, *parseVersion("33.0.3-cf.5"), Channel::Stable));

	// Nothing newer than the newest.
	CHECK(!pickUpdate(releases, *parseVersion("33.0.3-cf.7"), Channel::Beta));

	// A downloaded prerelease may only be kept/installed while the channel is Beta.
	CHECK(!cf::pendingAllowed(/*prerelease=*/true, Channel::Stable));
	CHECK(cf::pendingAllowed(/*prerelease=*/true, Channel::Beta));
	CHECK(cf::pendingAllowed(/*prerelease=*/false, Channel::Stable));
	CHECK(cf::pendingAllowed(/*prerelease=*/false, Channel::Beta));

	// Malformed or unexpected JSON gives nothing, never throws.
	CHECK(parseReleases("").empty());
	CHECK(parseReleases("{not json").empty());
	CHECK(parseReleases("{\"message\":\"API rate limit exceeded\"}").empty());
	CHECK(parseReleases("[1, \"x\", null]").empty());
	CHECK(parseReleases("[{\"tag_name\": 5, \"assets\": []}]").empty());

	// A digest that is not sha256, or not 64 hex digits, counts as no digest.
	const auto odd = parseReleases(
		R"([{"tag_name":"v33.0.3-cf.8","draft":false,"prerelease":false,"assets":[
		   {"name":"CertiFried-Studio-33.0.3-cf.8-Setup.exe","browser_download_url":"https://github.com/a/b/x.exe",
		    "digest":"sha512:abcd"}]},
		   {"tag_name":"v33.0.3-cf.10","draft":false,"prerelease":false,"assets":[
		   {"name":"CertiFried-Studio-33.0.3-cf.10-Setup.exe","browser_download_url":"https://github.com/a/b/y.exe",
		    "digest":"sha256:zz"}]},
		   {"tag_name":"not-a-version","draft":false,"prerelease":false,"assets":[]}])");
	CHECK(odd.size() == 2);
	for (const auto &r : odd) {
		CHECK(r.installer && r.installer->sha256.empty());
	}
	CHECK(!pickUpdate(odd, *parseVersion("33.0.3-cf.1"), Channel::Beta));

	// An asset for a different version than the tag is not the installer.
	const auto mismatched = parseReleases(
		R"([{"tag_name":"v33.0.3-cf.11","draft":false,"prerelease":false,"assets":[
		   {"name":"CertiFried-Studio-33.0.3-cf.10-Setup.exe","browser_download_url":"https://github.com/a/b/z.exe",
		    "digest":"sha256:1111111111111111111111111111111111111111111111111111111111111111"}]}])");
	CHECK(mismatched.size() == 1 && !mismatched[0].installer);

	return CHECK_RESULT();
}
