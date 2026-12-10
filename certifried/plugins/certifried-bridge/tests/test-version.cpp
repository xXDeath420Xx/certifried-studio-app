#include "check.hpp"
#include "updater/version.hpp"

using cf::CfVersion;
using cf::compareVersions;
using cf::parseVersion;

static bool same(const std::optional<CfVersion> &v, int major, int minor, int patch, int n)
{
	return v && v->major == major && v->minor == minor && v->patch == patch && v->cf == n;
}

int main()
{
	// Brief cases.
	CHECK(same(parseVersion("v33.0.3-cf.4"), 33, 0, 3, 4));
	CHECK(!parseVersion("33.1.0-beta1"));
	CHECK(compareVersions(*parseVersion("33.0.3-cf.10"), *parseVersion("33.0.3-cf.9")) > 0);
	CHECK(compareVersions(*parseVersion("33.1.0-cf.1"), *parseVersion("33.0.3-cf.99")) > 0);

	// The "v" is optional; everything else is exact.
	CHECK(same(parseVersion("33.0.3-cf.12"), 33, 0, 3, 12));
	CHECK(!parseVersion(""));
	CHECK(!parseVersion("v"));
	CHECK(!parseVersion("33.0.3"));
	CHECK(!parseVersion("33.0.3-cf."));
	CHECK(!parseVersion("33.0-cf.1"));
	CHECK(!parseVersion("33.0.3-cf.4x"));
	CHECK(!parseVersion(" 33.0.3-cf.4"));
	CHECK(!parseVersion("vv33.0.3-cf.4"));
	CHECK(!parseVersion("V33.0.3-cf.4"));
	CHECK(!parseVersion("33.0.3-cf.-1"));
	CHECK(!parseVersion("33.0.3-cf.99999999999")); // overflow is rejected, not wrapped

	// Ordering.
	CHECK(compareVersions(*parseVersion("33.0.3-cf.4"), *parseVersion("v33.0.3-cf.4")) == 0);
	CHECK(compareVersions(*parseVersion("33.0.3-cf.9"), *parseVersion("33.0.3-cf.10")) < 0);
	CHECK(compareVersions(*parseVersion("34.0.0-cf.1"), *parseVersion("33.9.9-cf.9")) > 0);
	CHECK(compareVersions(*parseVersion("33.0.4-cf.1"), *parseVersion("33.0.3-cf.50")) > 0);

	CHECK(cf::formatVersion(*parseVersion("v33.0.3-cf.4")) == "33.0.3-cf.4");

	return CHECK_RESULT();
}
