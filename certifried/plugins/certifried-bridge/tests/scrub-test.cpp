// Task 3.4: cf::scrub, the diagnostics file's filter. Each kind of secret is removed (literal secrets in their raw,
// JSON-escaped and URL-encoded forms; stream keys after key= and in rtmp(s) URLs; passwords, tokens and Authorization
// values in URLs, ini lines and JSON; oauth:/Bearer tokens; Twitch, Kick and YouTube stream key shapes; user:password@ in
// URLs), unrelated text is left byte for byte, and the privacy-guard words are removed case-insensitively and only as
// whole words, also with CRLF line ends, Unicode words and words full of regex metacharacters. The secrets here are
// random, made up at run time.

#include <windows.h>
#include <bcrypt.h>

#include <string>
#include <vector>

#include "check.hpp"
#include "services/scrub.hpp"

using cf::scrub;
using cf::scrubProfilePath;

static std::string randomToken(size_t n,
			       const char *alphabet = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")
{
	const size_t k = strlen(alphabet);
	std::vector<unsigned char> bytes(n);
	BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	std::string out;
	for (unsigned char b : bytes) {
		out += alphabet[b % k];
	}
	return out;
}

static bool contains(const std::string &hay, const std::string &needle)
{
	return hay.find(needle) != std::string::npos;
}

static void literalSecrets()
{
	const std::string pw = randomToken(24);
	const std::string token = randomToken(64, "0123456789abcdef");
	const std::string text = "ws password " + pw + " and engine token " + token + "\r\nagain " + pw + ".";
	const std::string out = scrub(text, {pw, token}, {});
	CHECK(!contains(out, pw));
	CHECK(!contains(out, token));
	CHECK(contains(out, "ws password [removed] and engine token [removed]\r\nagain [removed]."));

	// JSON-escaped and URL-encoded forms of a secret with special characters.
	const std::string special = randomToken(10) + "\"\\/+ &" + randomToken(6);
	std::string json;
	for (char c : special) {
		if (c == '"' || c == '\\') {
			json += '\\';
		}
		json += c;
	}
	std::string url;
	for (unsigned char c : special) {
		if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			url += static_cast<char>(c);
		} else {
			char hex[4];
			snprintf(hex, sizeof(hex), "%%%02X", c);
			url += hex;
		}
	}
	const std::string out2 = scrub("{\"x\":\"" + json + "\"} q=" + url + " raw " + special, {special}, {});
	CHECK(!contains(out2, json));
	CHECK(!contains(out2, url));
	CHECK(!contains(out2, special));

	// Too short to be a secret (would wreck ordinary text): left alone; empty: ignored.
	CHECK(scrub("a b c abc", {"abc", ""}, {}) == "a b c abc");
}

static void streamKeys()
{
	const std::string twitch = "live_" + randomToken(9, "0123456789") + "_" + randomToken(30);
	const std::string yt = randomToken(4) + "-" + randomToken(4) + "-" + randomToken(4) + "-" + randomToken(4) +
			       "-" + randomToken(4);
	const std::string kick = "sk_us-west-2_" + randomToken(24);
	const std::string generic = randomToken(28);

	// rtmp(s)://host/app/<key>: the key goes, the server stays.
	std::string out = scrub("Connecting to rtmp://live.twitch.tv/app/" + generic + " now", {}, {});
	CHECK(out == "Connecting to rtmp://live.twitch.tv/app/[removed] now");
	out = scrub("url=\"rtmps://fa723fc1b171.global-contribute.live-video.net:443/app/" + kick + "\"", {}, {});
	CHECK(!contains(out, kick));
	CHECK(contains(out, "rtmps://fa723fc1b171.global-contribute.live-video.net:443/app/"));
	out = scrub("RTMP://a.rtmp.youtube.com/live2/" + yt, {}, {});
	CHECK(out == "RTMP://a.rtmp.youtube.com/live2/[removed]");
	// A server URL without a key is unchanged.
	CHECK(scrub("server rtmp://live.twitch.tv/app and rtmps://x.example/app/", {}, {}) ==
	      "server rtmp://live.twitch.tv/app and rtmps://x.example/app/");

	// key= in a query string or an ini line; "key": in JSON; the shapes on their own.
	out = scrub("srt://1.2.3.4:9000?streamid=" + generic + "&passphrase=" + generic + "&latency=200", {}, {});
	CHECK(!contains(out, generic));
	CHECK(contains(out, "latency=200"));
	out = scrub("key=" + generic + "\r\nKey = " + generic + "\r\nother=1", {}, {});
	CHECK(!contains(out, generic));
	CHECK(contains(out, "\r\nother=1"));
	out = scrub("{\"settings\": {\"key\": \"" + generic + "\", \"server\": \"auto\"}}", {}, {});
	CHECK(out == "{\"settings\": {\"key\": \"[removed]\", \"server\": \"auto\"}}");
	out = scrub("twitch " + twitch + " yt " + yt + " kick " + kick + ".", {}, {});
	CHECK(out == "twitch [removed] yt [removed] kick [removed].");
	// Not keys: words that end in "key", hotkeys, a UUID, live_ words.
	CHECK(scrub("hotkey=F1 monkey=1 key_frames=2", {}, {}) == "hotkey=F1 monkey=1 key_frames=2");
	CHECK(scrub("id 123e4567-e89b-12d3-a456-426614174000", {}, {}) == "id 123e4567-e89b-12d3-a456-426614174000");
	CHECK(scrub("live_stream_started live_123", {}, {}) == "live_stream_started live_123");
}

static void passwordsAndTokens()
{
	const std::string t1 = randomToken(30);
	const std::string t2 = randomToken(40);
	// obs-websocket's config and URLs.
	std::string out = scrub("{\"server_password\":\"" + t1 + "\",\"server_port\":4455}", {}, {});
	CHECK(out == "{\"server_password\":\"[removed]\",\"server_port\":4455}");
	out = scrub("ws://127.0.0.1:4455/?password=" + t1, {}, {});
	CHECK(out == "ws://127.0.0.1:4455/?password=[removed]");
	// Twitch IRC oauth:, Bearer and OAuth headers, Authorization to the end of the line.
	out = scrub("PASS oauth:" + t1 + "\r\nAuthorization: Bearer " + t2 + "\r\nnext line", {}, {});
	CHECK(!contains(out, t1));
	CHECK(!contains(out, t2));
	CHECK(contains(out, "PASS oauth:[removed]"));
	CHECK(contains(out, "\r\nnext line"));
	out = scrub("Authorization: Basic " + t1 + " " + t2 + "\nx", {}, {});
	CHECK(out == "Authorization: [removed]\nx");
	out = scrub("header OAuth " + t1 + " end", {}, {});
	CHECK(out == "header OAuth [removed] end");
	out = scrub("bearer " + t2, {}, {});
	CHECK(out == "bearer [removed]");
	// access_token / refresh_token / client_secret in URLs and JSON (YouTube, Twitch, Kick OAuth).
	out = scrub("https://example.invalid/cb#access_token=" + t1 + "&token_type=bearer&scope=chat%3Aread", {}, {});
	CHECK(out == "https://example.invalid/cb#access_token=[removed]&token_type=bearer&scope=chat%3Aread");
	out = scrub("{\"access_token\": \"" + t1 + "\", \"refresh_token\":\"" + t2 + "\", \"expires_in\": 3600}", {},
		    {});
	CHECK(out == "{\"access_token\": \"[removed]\", \"refresh_token\":\"[removed]\", \"expires_in\": 3600}");
	out = scrub("client_secret='" + t1 + "' token=" + t2, {}, {});
	CHECK(out == "client_secret='[removed]' token=[removed]");
	// Final review m3: camelCase and other spellings of the same names, and names that end in token, secret, password
	// or apikey (Studio's and the platforms' JSON).
	out = scrub("{\"accessToken\":\"" + t1 + "\",\"refreshToken\": \"" + t2 + "\",\"expiresIn\":3600}", {}, {});
	CHECK(out == "{\"accessToken\":\"[removed]\",\"refreshToken\": \"[removed]\",\"expiresIn\":3600}");
	out = scrub("clientSecret=" + t1 + "&client-secret=" + t2, {}, {});
	CHECK(out == "clientSecret=[removed]&client-secret=[removed]");
	out = scrub("{\"twitchAccessToken\":\"" + t1 + "\",\"obsPassword\":\"" + t2 + "\"}", {}, {});
	CHECK(!contains(out, t1) && !contains(out, t2));
	out = scrub("YoutubeApiKey: " + t1 + "\nStreamKey=" + t2 + "\n", {}, {});
	CHECK(!contains(out, t1) && !contains(out, t2));
	out = scrub("Set_Cookie: a=" + t1 + "; b=" + t2 + "\nnext", {}, {});
	CHECK(out == "Set_Cookie: [removed]\nnext");
	// Names that only look alike stay: tokenType, tokens, hotkey, keyframes, secretary_count.
	const std::string plain = "{\"tokenType\":\"bearer\",\"tokens\":3,\"hotkey\":\"F5\",\"keyframes\":2,"
				  "\"secretary_count\":1,\"expires_in\":60}";
	CHECK(scrub(plain, {}, {}) == plain);
	// JSON inside a JSON string (escaped quotes).
	out = scrub("\"body\":\"{\\\"token\\\":\\\"" + t1 + "\\\"}\"", {}, {});
	CHECK(!contains(out, t1));
	// user:password@ in a URL.
	out = scrub("rtmp://user:" + t1 + "@ingest.example/app", {}, {});
	CHECK(out == "rtmp://[removed]@ingest.example/app");
	// A value that is already removed or empty is left as it is.
	CHECK(scrub("password= token=\"\"", {}, {}) == "password= token=\"\"");
}

static void untouched()
{
	const std::string log =
		"10:00:00.123: [performance-guard] facts gpu \"NVIDIA GeForce RTX 5080\" vram 16303 MB\r\n"
		"10:00:00.124: Loading module: obs-ffmpeg.dll\r\n"
		"10:00:01.000: video settings reset:\r\n\tbase resolution:   1920x1080\r\n"
		"10:00:02.000: [rtmp stream: 'simple_stream'] Connecting to RTMP URL rtmp://live.twitch.tv/app...\r\n"
		"\xE4\xB8\xAD\xE6\x96\x87 text, caf\xC3\xA9, emoji \xF0\x9F\x98\x80, bad byte \xFF end\r\n";
	CHECK(scrub(log, {}, {}) == log);
	CHECK(scrub("", {"secretvalue"}, {"word"}).empty());
}

static void privacyWords()
{
	// Case-insensitive, whole words only, CRLF kept.
	std::string out =
		scrub("My name is Alex.\r\nALEX called alexander and Alex's friend; malex.\r\n", {}, {"alex"});
	CHECK(out == "My name is [private].\r\n[private] called alexander and [private]'s friend; malex.\r\n");
	// Phrases, extra spaces in the setting.
	out = scrub("lives at 12 Main Street, 12 main streets", {}, {"  12 Main Street "});
	CHECK(out == "lives at [private], 12 main streets");
	// Regex metacharacters are plain text.
	out = scrub("I use C++ daily, c++17 too; not C+. a.b axb (x) [y] $z ^w", {},
		    {"c++", "a.b", "(x)", "[y]", "$z", "^w"});
	CHECK(out == "I use [private] daily, c++17 too; not C+. [private] axb [private] [private] [private] [private]");
	CHECK(scrub("star *** and .* and \\d", {}, {".*", "\\d", "***"}) ==
	      "star [private] and [private] and [private]");
	// Unicode: case folding beyond ASCII and word boundaries next to letters of other scripts.
	out = scrub("\xC3\x89MILE et \xC3\xA9mile, \xC3\xA9miles, M\xC3\x9CLLER m\xC3\xBCller", {},
		    {"\xC3\xA9mile", "m\xC3\xBCller"});
	CHECK(out == "[private] et [private], \xC3\xA9miles, [private] [private]");
	out = scrub("\xD0\x98\xD0\xB2\xD0\xB0\xD0\xBD \xD0\xB8\xD0\xB2\xD0\xB0\xD0\xBD\xD0\xBE\xD0\xB2", {},
		    {"\xD0\xB8\xD0\xB2\xD0\xB0\xD0\xBD"}); // Ivan, ivanov
	CHECK(out == "[private] \xD0\xB8\xD0\xB2\xD0\xB0\xD0\xBD\xD0\xBE\xD0\xB2");
	CHECK(scrub("x\xE4\xB8\xAD\xE6\x96\x87y \xE4\xB8\xAD\xE6\x96\x87", {}, {"\xE4\xB8\xAD\xE6\x96\x87"}) ==
	      "x\xE4\xB8\xAD\xE6\x96\x87y [private]");
	// Invalid UTF-8 around a word keeps every other byte.
	CHECK(scrub("\xFF word \xFE", {}, {"word"}) == "\xFF [private] \xFE");
	// Empty and whitespace words are ignored.
	CHECK(scrub("a b", {}, {"", "   "}) == "a b");
	// Words and secrets together.
	const std::string secret = randomToken(20);
	const std::string both = scrub("Alex key=" + secret, {secret}, {"alex"});
	if (both != "[private] key=[removed]") {
		std::printf("got: %s\n", both.c_str());
	}
	CHECK(both == "[private] key=[removed]");
}

static void profilePath()
{
	CHECK(scrubProfilePath("C:\\Users\\alex\\AppData\\x and c:/users/ALEX/Desktop and C:\\\\Users\\\\alex\\\\y",
			       "C:\\Users\\alex") ==
	      "%USERPROFILE%\\AppData\\x and %USERPROFILE%/Desktop and %USERPROFILE%\\\\y");
	CHECK(scrubProfilePath("C:\\Users\\alex2\\x", "C:\\Users\\alex") == "C:\\Users\\alex2\\x");
	CHECK(scrubProfilePath("C:\\Users\\alex", "C:\\Users\\alex") == "%USERPROFILE%");
	CHECK(scrubProfilePath("nothing", "") == "nothing");
}

int main()
{
	literalSecrets();
	streamKeys();
	passwordsAndTokens();
	untouched();
	privacyWords();
	profilePath();
	return CHECK_RESULT();
}
