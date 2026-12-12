#include "check.hpp"
#include "audio/sound-rules.hpp"

#include <cmath>
#include <limits>
#include <string>
#include <vector>

using nlohmann::json;

namespace {

std::string play(const json &params, cf::SoundPlay &out)
{
	out = cf::SoundPlay();
	return cf::parseSoundPlay(params, out);
}

void playParams()
{
	cf::SoundPlay p;
	CHECK(play({{"id", "s1"},
		    {"src", "https://x.test/a.mp3"},
		    {"volume", 0.5},
		    {"sinkId", "{0.0.0}.{a}"},
		    {"sinkLabel", "Speakers (Test)"}},
		   p) == "");
	CHECK(p.id == "s1" && p.src == "https://x.test/a.mp3" && p.volume == 0.5f);
	CHECK(p.sinkId == "{0.0.0}.{a}" && p.sinkLabel == "Speakers (Test)");

	// Optional fields: volume 0 (audio.js Number(undefined) || 0), sinkId default, sinkLabel "".
	CHECK(play({{"id", "s2"}, {"src", "https://x.test/a.mp3"}}, p) == "");
	CHECK(p.volume == 0 && p.sinkId == "default" && p.sinkLabel.empty());
	CHECK(play({{"id", "s2"}, {"src", "x"}, {"volume", nullptr}, {"sinkId", nullptr}, {"sinkLabel", nullptr}}, p) ==
	      "");
	CHECK(p.volume == 0 && p.sinkId == "default" && p.sinkLabel.empty());
	CHECK(play({{"id", "s2"}, {"src", "x"}, {"sinkId", ""}}, p) == "" && p.sinkId == "default");

	// Volume is clamped; NaN and infinities never pass through.
	CHECK(play({{"id", "a"}, {"src", "x"}, {"volume", 7}}, p) == "" && p.volume == 1.0f);
	CHECK(play({{"id", "a"}, {"src", "x"}, {"volume", -2}}, p) == "" && p.volume == 0.0f);
	CHECK(play({{"id", "a"}, {"src", "x"}, {"volume", std::numeric_limits<double>::quiet_NaN()}}, p) == "" &&
	      p.volume == 0.0f);
	CHECK(play({{"id", "a"}, {"src", "x"}, {"volume", std::numeric_limits<double>::infinity()}}, p) == "" &&
	      p.volume == 1.0f);
	CHECK(play({{"id", "a"}, {"src", "x"}, {"volume", 1}}, p) == "" && p.volume == 1.0f);

	// Wrong shapes.
	CHECK(play(json::array(), p) != "");
	CHECK(play(nullptr, p) != "");
	CHECK(play({{"src", "x"}}, p) != "");
	CHECK(play({{"id", 5}, {"src", "x"}}, p) != "");
	CHECK(play({{"id", ""}, {"src", "x"}}, p) != "");
	CHECK(play({{"id", std::string(128, 'a')}, {"src", "x"}}, p) == "");
	CHECK(play({{"id", std::string(129, 'a')}, {"src", "x"}}, p) != "");
	CHECK(play({{"id", "a"}}, p) != "");
	CHECK(play({{"id", "a"}, {"src", ""}}, p) != "");
	CHECK(play({{"id", "a"}, {"src", json::object()}}, p) != "");
	CHECK(play({{"id", "a"}, {"src", std::string(8192, 'a')}}, p) == "");
	CHECK(play({{"id", "a"}, {"src", std::string(8193, 'a')}}, p) != "");
	CHECK(play({{"id", "a"}, {"src", "x"}, {"volume", "0.5"}}, p) != "");
	CHECK(play({{"id", "a"}, {"src", "x"}, {"volume", true}}, p) != "");
	CHECK(play({{"id", "a"}, {"src", "x"}, {"sinkId", 3}}, p) != "");
	CHECK(play({{"id", "a"}, {"src", "x"}, {"sinkId", std::string(513, 'a')}}, p) != "");
	CHECK(play({{"id", "a"}, {"src", "x"}, {"sinkLabel", json::array()}}, p) != "");
	CHECK(play({{"id", "a"}, {"src", "x"}, {"sinkLabel", std::string(513, 'a')}}, p) != "");
}

void stopAndTone()
{
	std::optional<std::string> id;
	CHECK(cf::parseSoundStop({{"id", "s3"}}, id) == "" && id && *id == "s3");
	CHECK(cf::parseSoundStop({{"id", nullptr}}, id) == "" && !id);
	CHECK(cf::parseSoundStop(json::object(), id) == "" && !id);
	CHECK(cf::parseSoundStop(nullptr, id) == "" && !id);
	CHECK(cf::parseSoundStop({{"id", 3}}, id) != "");
	CHECK(cf::parseSoundStop({{"id", std::string(129, 'a')}}, id) != "");
	CHECK(cf::parseSoundStop(json::array(), id) != "");

	cf::ToneKind k;
	std::string sinkId, sinkLabel;
	CHECK(cf::parseSoundTone({{"kind", "confirm"}, {"sinkId", "{x}"}, {"sinkLabel", "Desk"}}, k, sinkId,
				 sinkLabel) == "");
	CHECK(k == cf::ToneKind::Confirm && sinkId == "{x}" && sinkLabel == "Desk");
	CHECK(cf::parseSoundTone({{"kind", "done"}}, k, sinkId, sinkLabel) == "");
	CHECK(k == cf::ToneKind::Done && sinkId == "default" && sinkLabel.empty());
	CHECK(cf::parseSoundTone({{"kind", "beep"}}, k, sinkId, sinkLabel) != "");
	CHECK(cf::parseSoundTone({{"kind", 1}}, k, sinkId, sinkLabel) != "");
	CHECK(cf::parseSoundTone(json::object(), k, sinkId, sinkLabel) != "");
	CHECK(cf::parseSoundTone({{"kind", "done"}, {"sinkId", 1}}, k, sinkId, sinkLabel) != "");
	CHECK(cf::parseSoundTone("done", k, sinkId, sinkLabel) != "");
}

void sources()
{
	using S = cf::SoundSource;
	const int port = 51234;
	CHECK(cf::classifySoundSource("https://cdn.example.com/s/a.mp3", port) == S::Remote);
	CHECK(cf::classifySoundSource("HTTPS://cdn.example.com/a.mp3", port) == S::Remote);
	CHECK(cf::classifySoundSource("https://cdn.example.com:8443/a.mp3?x=1#f", port) == S::Remote);
	CHECK(cf::classifySoundSource("http://127.0.0.1:51234/sounds/boot%20horn.mp3", port) == S::Engine);
	CHECK(cf::classifySoundSource("http://127.0.0.1:51234/sounds/12.mp3?from=dashboard", port) == S::Engine);
	CHECK(cf::enginePath("http://127.0.0.1:51234/sounds/12.mp3?from=dashboard", port) ==
	      "/sounds/12.mp3?from=dashboard");
	CHECK(cf::enginePath("https://x.test/a.mp3", port).empty());

	// Never: other schemes, the engine's address on another port or path, other hosts over http, odd characters.
	for (const char *bad : {
		     "file:///C:/Users/u/AppData/Roaming/x/Sounds/a.mp3",
		     "http://127.0.0.1:51235/sounds/a.mp3",
		     "http://127.0.0.1:51234/index.html",
		     "http://127.0.0.1:51234/auth?t=x",
		     "http://127.0.0.1:51234/sounds/",
		     "http://127.0.0.1:51234/sounds/a/b.mp3",
		     "http://127.0.0.1:51234/sounds/..%2Fx.mp3/..",
		     "http://127.0.0.1:51234/sounds/a.mp3#x",
		     "http://localhost:51234/sounds/a.mp3",
		     "http://127.0.0.1/sounds/a.mp3",
		     "http://127.0.0.1:51234@evil.test/sounds/a.mp3",
		     "http://cdn.example.com/a.mp3",
		     "https://",
		     "https:///a.mp3",
		     "https://x.test/a b.mp3",
		     "https://x.test/a\tb.mp3",
		     "https://x.test/a\x7f.mp3",
		     "https://x.test/a\"b.mp3",
		     "ftp://x.test/a.mp3",
		     "data:audio/wav;base64,AAAA",
		     "",
		     "C:\\Sounds\\a.mp3",
	     }) {
		if (cf::classifySoundSource(bad, port) != S::Refused) {
			std::fprintf(stderr, "not refused: %s\n", bad);
		}
		CHECK(cf::classifySoundSource(bad, port) == S::Refused);
	}
	// No engine yet (port 0): no engine source.
	CHECK(cf::classifySoundSource("http://127.0.0.1:0/sounds/a.mp3", 0) == S::Refused);
	CHECK(cf::classifySoundSource(std::string("https://x.test/a\0b.mp3", 22), port) == S::Refused);
}

void endpoints()
{
	using R = cf::EndpointChoice::Role;
	const std::vector<cf::Endpoint> list = {{"{0.0.0}.{spk}", "Speakers (Realtek)"},
						{"{0.0.0}.{hp}", "Headphones (USB)"},
						{"{0.0.0}.{hp2}", "Headphones (USB)"}};
	cf::EndpointChoice c = cf::pickEndpoint(list, "default", "Speakers (Realtek)");
	CHECK(c.role == R::Console && !c.fellBack);
	CHECK(cf::pickEndpoint(list, "", "").role == R::Console);
	CHECK(cf::pickEndpoint(list, "communications", "").role == R::Communications);
	c = cf::pickEndpoint(list, "{0.0.0}.{hp2}", "Speakers (Realtek)");
	CHECK(c.role == R::Device && c.id == "{0.0.0}.{hp2}" && !c.fellBack);
	// Unknown id (Electron's own device ids): the exact name; the first device with it.
	c = cf::pickEndpoint(list, "9f1c2e7a5b", "Headphones (USB)");
	CHECK(c.role == R::Device && c.id == "{0.0.0}.{hp}" && !c.fellBack);
	c = cf::pickEndpoint(list, "9f1c2e7a5b", "Speakers (Realtek)");
	CHECK(c.role == R::Device && c.id == "{0.0.0}.{spk}");
	// Exactly: case, spaces and Chromium's "Default - " prefix all differ.
	for (const char *label : {"speakers (realtek)", "Speakers (Realtek) ", "Default - Speakers (Realtek)", ""}) {
		c = cf::pickEndpoint(list, "9f1c2e7a5b", label);
		CHECK(c.role == R::Console && c.fellBack);
	}
	// Nothing plugged in.
	c = cf::pickEndpoint({}, "{0.0.0}.{spk}", "Speakers (Realtek)");
	CHECK(c.role == R::Console && c.fellBack);

	const json d = cf::deviceList(list);
	CHECK(d.is_array() && d.size() == 4);
	CHECK(d[0] == json({{"id", "default"}, {"label", "Default"}}));
	CHECK(d[1] == json({{"id", "{0.0.0}.{spk}"}, {"label", "Speakers (Realtek)"}}));
	CHECK(d[3]["id"] == "{0.0.0}.{hp2}");
	CHECK(cf::deviceList({}) == json::array({{{"id", "default"}, {"label", "Default"}}}));
}

void cookies()
{
	const std::string v(64, 'a');
	CHECK(cf::sessionFromSetCookie("cf_t_51234=" + v + "; HttpOnly; SameSite=Strict; Path=/", 51234) == v);
	CHECK(cf::sessionFromSetCookie("cf_t_51234=" + v, 51234) == v);
	CHECK(cf::sessionFromSetCookie("  cf_t_51234=" + v + " ;Path=/", 51234) == v);
	CHECK(cf::sessionFromSetCookie("cf_t_51235=" + v + "; Path=/", 51234).empty());
	CHECK(cf::sessionFromSetCookie("cf_t=" + v + "; Path=/", 51234).empty());
	CHECK(cf::sessionFromSetCookie("xcf_t_51234=" + v, 51234).empty());
	CHECK(cf::sessionFromSetCookie("cf_t_51234=" + std::string(15, 'a'), 51234).empty());
	CHECK(cf::sessionFromSetCookie("cf_t_51234=" + std::string(256, 'a'), 51234) == std::string(256, 'a'));
	CHECK(cf::sessionFromSetCookie("cf_t_51234=" + std::string(257, 'a'), 51234).empty());
	CHECK(cf::sessionFromSetCookie("cf_t_51234=" + std::string(20, 'a') + "\r\nX: y", 51234).empty());
	CHECK(cf::sessionFromSetCookie("cf_t_51234=" + std::string(20, 'a') + "=", 51234).empty());
	CHECK(cf::sessionFromSetCookie("", 51234).empty());
}

void mixing()
{
	std::vector<float> acc = {0.5f, -0.5f, 0.2f, 0.0f};
	const std::vector<float> a = {0.75f, -0.75f, 0.2f, 1.0f};
	cf::mixAdd(acc.data(), a.data(), acc.size(), 1.0f);
	CHECK(std::fabs(acc[0] - 1.25f) < 1e-6 && std::fabs(acc[1] + 1.25f) < 1e-6);
	cf::mixAdd(acc.data(), a.data(), acc.size(), 0.0f);
	CHECK(std::fabs(acc[2] - 0.4f) < 1e-6);
	cf::mixAdd(acc.data(), a.data(), acc.size(), 0.5f);
	CHECK(std::fabs(acc[3] - 1.5f) < 1e-6);
	acc.push_back(std::numeric_limits<float>::quiet_NaN());
	acc.push_back(std::numeric_limits<float>::infinity());
	acc.push_back(-std::numeric_limits<float>::infinity());
	cf::clampSamples(acc.data(), acc.size());
	CHECK(acc[0] == 1.0f && acc[1] == -1.0f);
	CHECK(std::fabs(acc[2] - 0.5f) < 1e-6);
	CHECK(acc[3] == 1.0f);
	CHECK(acc[4] == 0.0f && acc[5] == 1.0f && acc[6] == -1.0f);
	// Ten loud sounds at once: clamped, never wrapped.
	std::vector<float> sum(8, 0.0f);
	const std::vector<float> loud(8, 0.9f);
	for (int i = 0; i < 10; ++i) {
		cf::mixAdd(sum.data(), loud.data(), sum.size(), 1.0f);
	}
	cf::clampSamples(sum.data(), sum.size());
	CHECK(sum[7] == 1.0f);
}

void limits()
{
	CHECK(cf::kMaxSoundFileBytes == 64u * 1024 * 1024);
	CHECK(cf::kSoundBudgetBytes == 256u * 1024 * 1024);
	CHECK(cf::soundInputOk(8000, 1, false) && cf::soundInputOk(384000, 32, false) &&
	      cf::soundInputOk(44100, 2, false));
	CHECK(!cf::soundInputOk(1, 1, false) && !cf::soundInputOk(7999, 2, false) &&
	      !cf::soundInputOk(384001, 2, false));
	CHECK(!cf::soundInputOk(48000, 33, false) && !cf::soundInputOk(48000, -1, false));
	CHECK(!cf::soundInputOk(0, 2, false) && cf::soundInputOk(0, 2, true) && cf::soundInputOk(48000, 0, true));
	CHECK(!cf::soundInputOk(1, 0, true) && !cf::soundInputOk(0, 64, true));
	CHECK(cf::projectedOutFrames(1024, 48000, 48000) == 1024);
	CHECK(cf::projectedOutFrames(1, 44100, 48000) == 2);
	CHECK(cf::projectedOutFrames(8000, 8000, 48000) == 48000);
	CHECK(cf::projectedOutFrames(8000, 0, 48000) == 48000);
	CHECK(cf::projectedOutFrames(0, 48000, 48000) == 0 && cf::projectedOutFrames(-5, 48000, 48000) == 0);

	auto budget = std::make_shared<cf::SoundBudget>(100);
	CHECK(budget->take(60) && !budget->take(41) && budget->used() == 60 && budget->take(40) &&
	      budget->used() == 100);
	budget->give(100);
	CHECK(budget->used() == 0);
	budget->give(5); // never below zero
	CHECK(budget->used() == 0);
	{
		cf::BudgetHold a(budget), b(budget);
		CHECK(a.holdTotal(70) && a.held() == 70);
		CHECK(!b.holdTotal(31) && b.held() == 0 && budget->used() == 70); // refused: nothing taken
		CHECK(b.holdTotal(30) && budget->used() == 100);
		CHECK(a.holdTotal(50) && budget->used() == 80); // shrinking gives back
		CHECK(!a.holdTotal(71) && a.held() == 50);      // growing past the room keeps the old share
		a.release();
		CHECK(a.held() == 0 && budget->used() == 30);
		a.release(); // twice is harmless
		CHECK(budget->used() == 30);
	}
	CHECK(budget->used() == 0); // destroyed holds give everything back
	cf::BudgetHold none;
	CHECK(!none.holdTotal(1));
}

} // namespace

int main()
{
	limits();
	playParams();
	stopAndTone();
	sources();
	endpoints();
	cookies();
	mixing();
	return CHECK_RESULT();
}
