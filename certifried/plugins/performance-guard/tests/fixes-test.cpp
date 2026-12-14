// Fixes (Task 3.3): the canApply matrix (live, not live) x each fix, the fix ids findings point at, each fix's one step,
// the notice limiter, auto mode's steps and revert order with a fake clock, the status line and the
// performance_guard_latest JSON.

#include <cmath>
#include <limits>
#include <set>
#include <string>
#include <vector>

#include "check.hpp"
#include "fix-rules.hpp"
#include "output-busy.hpp"
#include "smoke-gate.hpp" // last: <windows.h>

using namespace cf::guard;

using Action = AutoMode::Action;
using Kind = AutoMode::Action::Kind;

static Finding finding(const char *id, Severity sev, std::vector<std::string> fixIds)
{
	return Finding{id, sev, std::string("Text for ") + id + ".", std::move(fixIds)};
}

// The findings analyze() makes, with the fix ids it gives them (findings.cpp).
static Finding renderLag()
{
	return finding(kFindRenderLag, Severity::Warning, {kFixLighterScenes, kFixLowerOutputResolution, kFixLowerFps});
}
static Finding encodeOverload()
{
	return finding(kFindEncodeOverload, Severity::Critical,
		       {kFixHardwareEncoder, kFixLowerOutputResolution, kFixLowerFps, kFixLowerBitrate});
}
static Finding manyBrowsers()
{
	return finding(kFindManyBrowserSources, Severity::Info, {kFixCloseBrowserSources});
}
// A warning that points at browser_fps_cap only (as vram_pressure does, among others).
static Finding vramBrowsers()
{
	return finding(kFindVramPressure, Severity::Warning, {kFixCloseBrowserSources});
}
static Finding networkDrop()
{
	return finding(kFindNetworkDrop, Severity::Warning, {kFixCheckNetwork, kFixLowerBitrate});
}

static void canApplyMatrix()
{
	// Live-safe fixes: allowed live and not live.
	for (FixId f : {FixId::LowerBitrate10, FixId::HideOptionalSources, FixId::BrowserFpsCap}) {
		CHECK(isLiveSafe(f));
		CHECK(canApply(f, false));
		CHECK(canApply(f, true));
	}
	// Never while live; fine when not live.
	for (FixId f : {FixId::SwitchEncoder, FixId::LowerOutputRes, FixId::LowerFps}) {
		CHECK(!isLiveSafe(f));
		CHECK(canApply(f, false));
		CHECK(!canApply(f, true));
	}
	// Every fix is in the list once.
	std::set<FixId> seen(std::begin(kAllFixes), std::end(kAllFixes));
	CHECK(seen.size() == 6);
}

static void ids()
{
	CHECK(std::string(fixId(FixId::LowerBitrate10)) == "lower_bitrate_10");
	CHECK(std::string(fixId(FixId::HideOptionalSources)) == "hide_optional_sources");
	CHECK(std::string(fixId(FixId::BrowserFpsCap)) == "browser_fps_cap");
	CHECK(std::string(fixId(FixId::SwitchEncoder)) == "switch_encoder");
	CHECK(std::string(fixId(FixId::LowerOutputRes)) == "lower_output_res");
	CHECK(std::string(fixId(FixId::LowerFps)) == "lower_fps");
	for (FixId f : kAllFixes) {
		CHECK(fixFromId(fixId(f)) == f);
		CHECK(std::string(fixTitle(f)).size() > 3);
		const std::string why = fixExplanation(f);
		CHECK(!why.empty() && why.back() == '.' && why.find('\n') == std::string::npos);
	}
	// Advice ids and junk are not fixes.
	CHECK(!fixFromId(kFixCoolGpu));
	CHECK(!fixFromId(kFixCheckNetwork));
	CHECK(!fixFromId(""));
	CHECK(!fixFromId("LOWER_FPS"));
	CHECK(!fixFromId("lower_fps "));

	// The fix ids findings carry are the fixes' own ids (one vocabulary for the dock and performance_guard_latest).
	CHECK(fixFromId(kFixLowerOutputResolution) == FixId::LowerOutputRes);
	CHECK(fixFromId(kFixLowerFps) == FixId::LowerFps);
	CHECK(fixFromId(kFixHardwareEncoder) == FixId::SwitchEncoder);
	CHECK(fixFromId(kFixLowerBitrate) == FixId::LowerBitrate10);
	CHECK(fixFromId(kFixCloseBrowserSources) == FixId::BrowserFpsCap);
	CHECK(fixFromId(kFixLighterScenes) == FixId::HideOptionalSources);

	// Every fix id analyze() can put on a finding is a fix or advice.
	StatsWindow w;
	Sample bad;
	bad.renderTotal = bad.encodeTotal = bad.netTotal = 100;
	bad.renderLagged = bad.encodeSkipped = bad.netDropped = 50;
	bad.gpuUtil = 99.0;
	bad.gpuTempC = 95.0;
	bad.vramUsedMB = 99;
	bad.vramBudgetMB = 100;
	bad.browserSourcesActive = 9;
	for (int i = 0; i < 10; ++i) {
		w.push(bad);
	}
	const auto all = analyze(w, {GpuVendor::Nvidia, nullptr});
	CHECK(all.size() == 7);
	for (const Finding &f : all) {
		for (const std::string &id : f.fixIds) {
			CHECK(fixFromId(id) || id == kFixCoolGpu || id == kFixCheckNetwork);
		}
	}
}

static void fixesForFindings()
{
	CHECK(fixesFor({}).empty());
	CHECK((fixesFor({renderLag()}) ==
	       std::vector<FixId>{FixId::HideOptionalSources, FixId::LowerOutputRes, FixId::LowerFps}));
	// De-duplicated, in finding order; advice ids skipped.
	CHECK((fixesFor({networkDrop(), encodeOverload()}) ==
	       std::vector<FixId>{FixId::LowerBitrate10, FixId::SwitchEncoder, FixId::LowerOutputRes,
				  FixId::LowerFps}));
	CHECK((fixesFor({finding("gpu_hot", Severity::Critical, {kFixCoolGpu})}).empty()));
	CHECK((fixesFor({finding("x", Severity::Info, {"unknown", "lower_fps", "lower_fps"})}) ==
	       std::vector<FixId>{FixId::LowerFps}));
}

static void bitrate()
{
	CHECK(lowerBitrate10(6000) == 5400);
	CHECK(lowerBitrate10(4500) == 4050);
	CHECK(lowerBitrate10(1001) == 900); // rounded down
	CHECK(lowerBitrate10(556) == 500);  // exactly the floor
	CHECK(!lowerBitrate10(555));        // 499 would be below it
	CHECK(!lowerBitrate10(0));
	CHECK(!lowerBitrate10(-6000));
	CHECK(lowerBitrate10(std::numeric_limits<int64_t>::max()).has_value()); // no overflow
	CHECK(*lowerBitrate10(std::numeric_limits<int64_t>::max()) > 0);

	CHECK(bitrateControlled("CBR"));
	CHECK(bitrateControlled("vbr"));
	CHECK(bitrateControlled("ABR"));
	CHECK(bitrateControlled("VBR_LAT"));
	CHECK(bitrateControlled("HQCBR"));
	CHECK(bitrateControlled("HQVBR"));
	CHECK(bitrateControlled(""));
	CHECK(!bitrateControlled("CQP"));
	CHECK(!bitrateControlled("CRF"));
	CHECK(!bitrateControlled("ICQ"));
	CHECK(!bitrateControlled("lossless"));
	CHECK(!bitrateControlled("CBRX"));
}

static void resolution()
{
	const Resolution fhd{1920, 1080};
	CHECK(lowerOutputResolution(fhd, fhd) == (Resolution{1664, 936}));
	CHECK(lowerOutputResolution(fhd, {1664, 936}) == (Resolution{1280, 720}));
	CHECK(!lowerOutputResolution(fhd, {1280, 720}));
	CHECK(!lowerOutputResolution(fhd, {852, 480}));
	CHECK(lowerOutputResolution({2560, 1440}, {2560, 1440}) == (Resolution{1920, 1080}));
	CHECK(lowerOutputResolution({3840, 2160}, {3840, 2160}) == (Resolution{2560, 1440}));
	// Between ladder steps: the next step below.
	CHECK(lowerOutputResolution({1920, 1200}, {1920, 1200}) == (Resolution{1728, 1080}));
	CHECK(lowerOutputResolution(fhd, {1700, 1000}) == (Resolution{1664, 936}));
	// Ultrawide canvas: its own aspect, width a multiple of 4.
	CHECK(lowerOutputResolution({3440, 1440}, {3440, 1440}) == (Resolution{2580, 1080}));
	const auto uw = lowerOutputResolution({3440, 1440}, {2580, 1080});
	CHECK(uw && uw->height == 936 && uw->width % 4 == 0 && uw->width == 2236);
	CHECK(!lowerOutputResolution({0, 0}, fhd));
	CHECK(!lowerOutputResolution(fhd, {0, 0}));
	CHECK(!lowerOutputResolution({1920, 0}, fhd));
}

static void fps()
{
	CHECK(lowerFps({60, 1}) == (Fps{30, 1}));
	CHECK(lowerFps({60000, 1001}) == (Fps{30000, 1001}));
	CHECK(lowerFps({120, 1}) == (Fps{60, 1}));
	CHECK(lowerFps({144, 1}) == (Fps{72, 1}));
	CHECK(lowerFps({50, 1}) == (Fps{25, 1}));
	CHECK(lowerFps({75, 1}) == (Fps{75, 2})); // odd numerator: the denominator doubles
	CHECK(lowerFps({48, 1}) == (Fps{30, 1}));
	CHECK(lowerFps({31, 1}) == (Fps{30, 1}));
	CHECK(!lowerFps({30, 1}));
	CHECK(!lowerFps({30000, 1001}));
	CHECK(!lowerFps({24, 1}));
	CHECK(!lowerFps({0, 1}));
	CHECK(!lowerFps({60, 0}));
}

static void encoderSwitch()
{
	// Simple output mode: OBS's short names.
	CHECK(switchEncoderTarget(false, "x264", Encoder::NvencH264) == std::string("nvenc"));
	CHECK(switchEncoderTarget(false, "x264_lowcpu", Encoder::AmfH264) == std::string("amd"));
	CHECK(switchEncoderTarget(false, "x264", Encoder::QsvH264) == std::string("qsv"));
	CHECK(!switchEncoderTarget(false, "nvenc", Encoder::NvencH264)); // already hardware
	CHECK(!switchEncoderTarget(false, "", Encoder::NvencH264));
	CHECK(!switchEncoderTarget(false, "x264", Encoder::X264));      // nothing better
	CHECK(!switchEncoderTarget(false, "x264", Encoder::NvencHevc)); // R34: H.264 only
	CHECK(!switchEncoderTarget(false, "x264", Encoder::NvencAv1));

	// Advanced mode: an encoder type id that is registered.
	CHECK(switchEncoderTarget(true, "obs_x264", Encoder::NvencH264, {"obs_x264", "obs_nvenc_h264_tex"}) ==
	      std::string("obs_nvenc_h264_tex"));
	CHECK(switchEncoderTarget(true, "obs_x264", Encoder::NvencH264, {"ffmpeg_nvenc", "jim_nvenc"}) ==
	      std::string("jim_nvenc"));
	CHECK(switchEncoderTarget(true, "obs_x264", Encoder::AmfH264, {"h264_texture_amf"}) ==
	      std::string("h264_texture_amf"));
	CHECK(switchEncoderTarget(true, "obs_x264", Encoder::QsvH264, {"obs_qsv11_v2"}) == std::string("obs_qsv11_v2"));
	CHECK(!switchEncoderTarget(true, "obs_x264", Encoder::NvencH264, {}));
	CHECK(!switchEncoderTarget(true, "obs_x264", Encoder::NvencH264, {"obs_qsv11_v2"}));
	CHECK(!switchEncoderTarget(true, "obs_nvenc_h264_tex", Encoder::NvencH264, {"obs_nvenc_h264_tex"}));
	CHECK(!switchEncoderTarget(true, "x264", Encoder::NvencH264, {"obs_nvenc_h264_tex"})); // simple name in adv
}

static void browser()
{
	// OBS's frame rate (60) used, no shutdown: capped to a custom 30 and shut down when hidden.
	CHECK(browserCap({false, 30, false}, 60.0) == (BrowserFps{true, 30, true}));
	CHECK(browserCap({true, 60, true}, 60.0) == (BrowserFps{true, 30, true}));
	// Already 30 or less: only the shutdown changes; a lower custom rate is kept.
	CHECK(browserCap({true, 24, false}, 60.0) == (BrowserFps{true, 24, true}));
	CHECK(browserCap({false, 30, false}, 30.0) == (BrowserFps{false, 30, true}));
	CHECK(browserCap({false, 30, false}, 29.97) == (BrowserFps{false, 30, true}));
	// Nothing to change.
	CHECK(!browserCap({true, 30, true}, 60.0));
	CHECK(!browserCap({false, 60, true}, 30.0)); // follows OBS's 30
	// Junk custom rates are capped too.
	CHECK(browserCap({true, 100000, true}, 60.0) == (BrowserFps{true, 30, true}));
	CHECK(browserCap({false, 30, true}, std::nan("")) == (BrowserFps{true, 30, true})); // unknown OBS rate: cap
}

static void notices()
{
	NoticeLimiter n;
	CHECK(n.allow("render_lag", 0.0));
	CHECK(!n.allow("render_lag", 1.0));
	CHECK(!n.allow("render_lag", 599.9));
	CHECK(n.allow("gpu_hot", 10.0)); // per id
	CHECK(n.allow("render_lag", 600.0));
	CHECK(!n.allow("render_lag", 700.0));
	CHECK(!n.allow("render_lag", 500.0)); // backwards
	CHECK(!n.allow("x", std::nan("")));
	CHECK(!n.allow("x", std::numeric_limits<double>::infinity()));

	// Bounded: the oldest id is forgotten past kMaxIds.
	NoticeLimiter b;
	for (size_t i = 0; i < NoticeLimiter::kMaxIds + 10; ++i) {
		CHECK(b.allow("id" + std::to_string(i), static_cast<double>(i)));
	}
	CHECK(b.allow("id0", 100.0));   // forgotten, so allowed again
	CHECK(!b.allow("id73", 100.0)); // the newest are remembered
}

static std::function<bool(FixId)> all()
{
	return [](FixId) {
		return true;
	};
}

static void autoSteps()
{
	AutoMode a;
	// Off: nothing.
	CHECK(a.tick(0, true, {renderLag()}, all()).empty());
	CHECK(a.tick(100, true, {renderLag()}, all()).empty());

	a.enable();
	// A finding while live: the first step after it has lasted 30 s.
	CHECK(a.tick(1000, true, {renderLag()}, all()).empty());
	CHECK(a.tick(1029, true, {renderLag()}, all()).empty());
	CHECK((a.tick(1030, true, {renderLag()}, all()) ==
	       std::vector<Action>{{Kind::Apply, FixId::HideOptionalSources}}));
	// render_lag has no other live-safe fix: nothing more, ever.
	CHECK(a.tick(1060, true, {renderLag()}, all()).empty());
	CHECK(a.tick(1200, true, {renderLag()}, all()).empty());
	CHECK((a.applied() == std::vector<FixId>{FixId::HideOptionalSources}));
}

static void autoOneStepPer30s()
{
	AutoMode a;
	a.enable();
	const std::vector<Finding> f{encodeOverload(), renderLag()};
	// Not-live-safe fixes (switch_encoder, lower_output_res, lower_fps) are skipped.
	CHECK(a.tick(0, true, f, all()).empty());
	CHECK((a.tick(30, true, f, all()) == std::vector<Action>{{Kind::Apply, FixId::LowerBitrate10}}));
	CHECK(a.tick(45, true, f, all()).empty());
	CHECK(a.tick(59.9, true, f, all()).empty());
	CHECK((a.tick(60, true, f, all()) == std::vector<Action>{{Kind::Apply, FixId::HideOptionalSources}}));
	CHECK(a.tick(90, true, f, all()).empty());
	CHECK((a.applied() == std::vector<FixId>{FixId::LowerBitrate10, FixId::HideOptionalSources}));
}

static void autoOnlyWhileLive()
{
	AutoMode a;
	a.enable();
	CHECK(a.tick(0, false, {renderLag()}, all()).empty());
	CHECK(a.tick(100, false, {renderLag()}, all()).empty());
	// Going live starts the 30 s.
	CHECK(a.tick(200, true, {renderLag()}, all()).empty());
	CHECK(a.tick(229, true, {renderLag()}, all()).empty());
	CHECK(a.tick(230, true, {renderLag()}, all()).size() == 1);
}

static void autoRevertOrder()
{
	AutoMode a;
	a.enable();
	const std::vector<Finding> f{encodeOverload(), renderLag()};
	a.tick(0, true, f, all());
	a.tick(30, true, f, all());
	a.tick(60, true, f, all());
	CHECK(a.applied().size() == 2);
	// Clean from 100: nothing for 5 minutes, then both, newest first.
	CHECK(a.tick(100, true, {}, all()).empty());
	CHECK(a.tick(399, true, {}, all()).empty());
	CHECK((a.tick(400, true, {}, all()) ==
	       std::vector<Action>{{Kind::Revert, FixId::HideOptionalSources}, {Kind::Revert, FixId::LowerBitrate10}}));
	CHECK(a.applied().empty());
	CHECK(a.tick(1000, true, {}, all()).empty());
}

static void autoCleanInterrupted()
{
	AutoMode a;
	a.enable();
	a.tick(0, true, {networkDrop()}, all());
	CHECK(a.tick(30, true, {networkDrop()}, all()).size() == 1); // lower_bitrate_10
	CHECK(a.tick(100, true, {}, all()).empty());                 // clean from 100
	CHECK(a.tick(350, true, {networkDrop()}, all()).empty());    // back: the clean time starts over
	CHECK(a.tick(360, true, {}, all()).empty());                 // clean from 360
	CHECK(a.tick(659, true, {}, all()).empty());
	CHECK((a.tick(660, true, {}, all()) == std::vector<Action>{{Kind::Revert, FixId::LowerBitrate10}}));
}

static void autoStoppedCountsAsClean()
{
	AutoMode a;
	a.enable();
	a.tick(0, true, {networkDrop()}, all());
	CHECK(a.tick(30, true, {networkDrop()}, all()).size() == 1);
	// The stream stopped; a finding offline (preview render lag) does not keep live fixes in place.
	CHECK(a.tick(40, false, {renderLag()}, all()).empty());
	CHECK(a.tick(339, false, {renderLag()}, all()).empty());
	CHECK((a.tick(340, false, {renderLag()}, all()) == std::vector<Action>{{Kind::Revert, FixId::LowerBitrate10}}));
}

static void autoDisableReverts()
{
	AutoMode a;
	a.enable();
	const std::vector<Finding> f{encodeOverload(), renderLag()};
	a.tick(0, true, f, all());
	a.tick(30, true, f, all());
	a.tick(60, true, f, all());
	CHECK((a.disable() ==
	       std::vector<Action>{{Kind::Revert, FixId::HideOptionalSources}, {Kind::Revert, FixId::LowerBitrate10}}));
	CHECK(!a.enabled());
	CHECK(a.applied().empty());
	CHECK(a.tick(90, true, f, all()).empty());
	CHECK(a.disable().empty());
}

static void autoPossibleAndForget()
{
	AutoMode a;
	a.enable();
	const std::vector<Finding> f{encodeOverload(), renderLag()};
	// lower_bitrate_10 not possible (not streaming, or no dynamic bitrate): the next live-safe fix.
	auto noBitrate = [](FixId x) {
		return x != FixId::LowerBitrate10;
	};
	a.tick(0, true, f, noBitrate);
	CHECK((a.tick(30, true, f, noBitrate) == std::vector<Action>{{Kind::Apply, FixId::HideOptionalSources}}));
	CHECK(a.tick(60, true, f, noBitrate).empty());

	// Undone by hand: auto mode no longer owns it and never reverts it; it may apply it again later.
	a.forget(FixId::HideOptionalSources);
	CHECK(a.applied().empty());
	CHECK((a.tick(90, true, f, noBitrate) == std::vector<Action>{{Kind::Apply, FixId::HideOptionalSources}}));

	// A failed apply is not tried again while the problem lasts...
	a.forget(FixId::HideOptionalSources, true);
	CHECK(a.tick(120, true, f, noBitrate).empty());
	CHECK(a.tick(500, true, f, noBitrate).empty());
	// ...and is tried again once the findings cleared and came back.
	CHECK(a.tick(510, true, {}, noBitrate).empty());
	CHECK(a.tick(520, true, f, noBitrate).empty());
	CHECK((a.tick(550, true, f, noBitrate) == std::vector<Action>{{Kind::Apply, FixId::HideOptionalSources}}));
}

static void autoStepSpacing()
{
	AutoMode a;
	a.enable();
	const std::vector<Finding> f{encodeOverload(), renderLag()};
	a.tick(0, true, f, all());
	CHECK(a.tick(30, true, f, all()).size() == 1);
	// Cleared at 40, back at 45: 30 s from 45 (75), and at least 30 s after the last step.
	CHECK(a.tick(40, true, {}, all()).empty());
	CHECK(a.tick(45, true, f, all()).empty());
	CHECK(a.tick(74, true, f, all()).empty());
	CHECK((a.tick(75, true, f, all()) == std::vector<Action>{{Kind::Apply, FixId::HideOptionalSources}}));
	// Junk time is ignored.
	CHECK(a.tick(std::nan(""), true, f, all()).empty());
}

// I3 (fix round 1): an info finding (many_browser_sources) never makes auto mode step, and does not keep its fixes in
// place either: "clean" is no warning or critical finding while live.
static void autoIgnoresInfo()
{
	AutoMode a;
	a.enable();
	CHECK(a.tick(0, true, {manyBrowsers()}, all()).empty());
	CHECK(a.tick(30, true, {manyBrowsers()}, all()).empty());
	CHECK(a.tick(3600, true, {manyBrowsers()}, all()).empty());
	CHECK(a.applied().empty());

	// A warning applies hide_optional_sources; once only the info finding is left, it is clean and reverted after 5
	// minutes.
	a.tick(4000, true, {renderLag(), manyBrowsers()}, all());
	CHECK((a.tick(4030, true, {renderLag(), manyBrowsers()}, all()) ==
	       std::vector<Action>{{Kind::Apply, FixId::HideOptionalSources}}));
	CHECK(a.tick(4100, true, {manyBrowsers()}, all()).empty());
	CHECK(a.tick(4399, true, {manyBrowsers()}, all()).empty());
	CHECK((a.tick(4400, true, {manyBrowsers()}, all()) ==
	       std::vector<Action>{{Kind::Revert, FixId::HideOptionalSources}}));
	// Info alongside a warning does not add the info finding's fixes: render_lag's live-safe fix only.
	AutoMode b;
	b.enable();
	b.tick(0, true, {manyBrowsers(), renderLag()}, all());
	CHECK((b.tick(30, true, {manyBrowsers(), renderLag()}, all()) ==
	       std::vector<Action>{{Kind::Apply, FixId::HideOptionalSources}}));
	CHECK(b.tick(60, true, {manyBrowsers(), renderLag()}, all()).empty());
}

// Final review I1 (spec 8): while live, auto mode by itself only lowers the bitrate and hides optional sources. It never
// caps browser sources (each overlay would reload, and sources nobody marked optional would change), however long
// vram_pressure lasts and whatever else is found. A person's own Apply while live stays allowed.
static void autoNeverCapsBrowsers()
{
	CHECK(isAutoAllowed(FixId::LowerBitrate10));
	CHECK(isAutoAllowed(FixId::HideOptionalSources));
	for (FixId f : {FixId::BrowserFpsCap, FixId::SwitchEncoder, FixId::LowerOutputRes, FixId::LowerFps}) {
		CHECK(!isAutoAllowed(f));
	}
	CHECK(isLiveSafe(FixId::BrowserFpsCap) && canApply(FixId::BrowserFpsCap, true));

	// vram_pressure pointing at browser_fps_cap only, for an hour while live: auto mode does nothing.
	AutoMode a;
	a.enable();
	for (int t = 0; t <= 3600; ++t) {
		CHECK(a.tick(t, true, {vramBrowsers()}, all()).empty());
	}
	CHECK(a.applied().empty());

	// The real vram_pressure (findings.cpp: hide_optional_sources, browser_fps_cap) with every other finding: only the
	// bitrate and the optional sources, never browser_fps_cap.
	const Finding realVram =
		finding(kFindVramPressure, Severity::Warning, {kFixLighterScenes, kFixCloseBrowserSources});
	const std::vector<Finding> everything{realVram, encodeOverload(), renderLag(), networkDrop(), manyBrowsers()};
	AutoMode b;
	b.enable();
	for (int t = 0; t <= 3600; ++t) {
		for (const Action &x : b.tick(t, true, everything, all())) {
			CHECK(x.fix != FixId::BrowserFpsCap);
		}
	}
	CHECK((b.applied() == std::vector<FixId>{FixId::HideOptionalSources, FixId::LowerBitrate10}));
}

// I1 (fix rounds 1-2): an output between libobs's "starting" and "start"/"activate"/"stop" signals is busy, so the
// not-live fixes cannot run while a stream is still connecting; the live-safe ones still can. No timer: an output that
// waits for ever (an SRT listener) stays busy, and a start that fails at once never signals "starting" at all.
static void outputsStarting()
{
	cf::OutputStarts s;
	CHECK(!s.any());
	CHECK(!cf::outputsBusy(false, false, s.any()));

	// obs_output_start succeeded: "starting"; connecting, active nowhere yet.
	s.starting(0x1000);
	CHECK(s.any() && s.isStarting(0x1000));
	const bool busy = cf::outputsBusy(false, false, s.any());
	CHECK(busy);
	for (FixId f : {FixId::SwitchEncoder, FixId::LowerOutputRes, FixId::LowerFps}) {
		CHECK(!canApply(f, busy));
	}
	for (FixId f : {FixId::LowerBitrate10, FixId::HideOptionalSources, FixId::BrowserFpsCap}) {
		CHECK(canApply(f, busy));
	}
	// Connected: "start" (or "activate") ends the start; from here on the output is active.
	s.ended(0x1000);
	CHECK(!s.any());
	CHECK(cf::outputsBusy(false, true, s.any()));

	// Waiting for a caller for ever: busy however long (there is no time in the rule), until "stop".
	s.starting(0x2000);
	for (int i = 0; i < 1000; ++i) {
		CHECK(cf::outputsBusy(false, false, s.any()));
	}
	s.ended(0x2000); // "stop": gave up
	CHECK(!cf::outputsBusy(false, false, s.any()));

	// A start that fails at once: the frontend sent STREAMING_STARTING, but libobs never signalled "starting".
	CHECK(!cf::outputsBusy(false, false, s.any()));

	// Outputs are independent; a repeated "starting" (the delayed start signals it again) counts once.
	s.starting(1);
	s.starting(2);
	s.starting(2);
	CHECK(s.size() == 2);
	s.ended(1);
	CHECK(s.any() && s.isStarting(2) && !s.isStarting(1));
	// An output that is gone (its weak reference expired) is forgotten.
	s.forget(2);
	CHECK(!s.any());
	// Junk: key 0 is ignored, ending an unknown output is harmless, the set is bounded.
	s.starting(0);
	s.ended(12345);
	CHECK(!s.any());
	for (std::uintptr_t k = 1; k <= 300; ++k) {
		s.starting(k);
	}
	CHECK(s.size() == cf::OutputStarts::kMax);

	// The frontend's own word (an output runs, or a stream is being prepared) or an active output is busy alone.
	CHECK(cf::outputsBusy(true, false, false));
	CHECK(cf::outputsBusy(false, true, false));
	CHECK(!cf::outputsBusy(false, false, false));
}

// Final review m9: the smoke vendors need CF_SMOKE=1 and the marker file next to the exe, never one alone.
static void smokeGateRule()
{
	CHECK(cf::smokeGate(true, true));
	CHECK(!cf::smokeGate(true, false));
	CHECK(!cf::smokeGate(false, true));
	CHECK(!cf::smokeGate(false, false));
	CHECK(cf::smokeMarkerPath(L"C:\\App\\bin\\64bit\\certifried-studio.exe") ==
	      L"C:\\App\\bin\\64bit\\certifried-smoke-test.txt");
	CHECK(cf::smokeMarkerPath(L"noslash.exe").empty());

	// This test's own exe: no marker yet, so CF_SMOKE=1 alone is not enough.
	std::wstring exe(32768, L'\0');
	exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
	const std::wstring marker = cf::smokeMarkerPath(exe);
	DeleteFileW(marker.c_str());
	SetEnvironmentVariableW(L"CF_SMOKE", L"1");
	CHECK(cf::smokeEnvOn());
	CHECK(!cf::smokeMarkerPresent());
	CHECK(!cf::smokeAllowed());
	// With the marker: on. "1 " or "true" in the variable is not "1".
	HANDLE h = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
	CHECK(h != INVALID_HANDLE_VALUE);
	if (h != INVALID_HANDLE_VALUE) {
		CloseHandle(h);
	}
	CHECK(cf::smokeMarkerPresent());
	CHECK(cf::smokeAllowed());
	SetEnvironmentVariableW(L"CF_SMOKE", L"true");
	CHECK(!cf::smokeAllowed());
	SetEnvironmentVariableW(L"CF_SMOKE", L"1 ");
	CHECK(!cf::smokeAllowed());
	SetEnvironmentVariableW(L"CF_SMOKE", nullptr);
	CHECK(!cf::smokeAllowed());
	DeleteFileW(marker.c_str());
	// A folder of that name is no marker.
	CreateDirectoryW(marker.c_str(), nullptr);
	SetEnvironmentVariableW(L"CF_SMOKE", L"1");
	CHECK(!cf::smokeMarkerPresent() && !cf::smokeAllowed());
	SetEnvironmentVariableW(L"CF_SMOKE", nullptr);
	RemoveDirectoryW(marker.c_str());
}

// Final review m10: a recording that shares the stream's encoder is named in both texts.
static void bitrateTexts()
{
	CHECK(bitrateDetail(6000, 5400, false) == "6000 -> 5400 kbps.");
	CHECK(bitrateDetail(6000, 5400, true) == std::string("6000 -> 5400 kbps.") + kBitrateSharedNote);
	CHECK(bitrateAppliedMessage(6000, 5400, false) == "The stream bitrate is now 5400 kbps (was 6000).");
	const std::string shared = bitrateAppliedMessage(6000, 5400, true);
	CHECK(shared.find("recording") != std::string::npos && shared.find("5400") != std::string::npos);
}

// Final review m2: before FINISHED_LOADING the frontend's proc does not exist yet: busy, no warning; after it, a missing
// proc is busy and warned about once; a present proc's answer is used.
static void frontendBusy()
{
	for (const bool found : {false, true}) {
		for (const bool busy : {false, true}) {
			const FrontendBusy early = frontendBusyAnswer(false, found, busy);
			CHECK(early.busy && !early.warnMissing);
		}
	}
	const FrontendBusy missing = frontendBusyAnswer(true, false, false);
	CHECK(missing.busy && missing.warnMissing);
	CHECK(!frontendBusyAnswer(true, true, false).busy && !frontendBusyAnswer(true, true, false).warnMissing);
	CHECK(frontendBusyAnswer(true, true, true).busy && !frontendBusyAnswer(true, true, true).warnMissing);
}

static void status()
{
	CHECK(statusLevel({}) == StatusLevel::Green);
	CHECK(statusLevel({manyBrowsers()}) == StatusLevel::Green);
	CHECK(statusLevel({manyBrowsers(), renderLag()}) == StatusLevel::Amber);
	CHECK(statusLevel({renderLag(), encodeOverload()}) == StatusLevel::Red);
	CHECK(std::string(statusText({})).size() > 3);
	CHECK(std::string(statusText({manyBrowsers()})) == statusText({}));

	// Final review I2: "Frames are being lost" only when render_lag, encode_overload or network_drop is there.
	const std::string lost = kStatusLosingFrames;
	CHECK(statusText({renderLag()}) == lost);
	CHECK(statusText({renderLag(), encodeOverload()}) == lost);
	CHECK(statusText({networkDrop()}) == lost);
	CHECK(statusText({encodeOverload()}) == lost);
	// gpu_hot alone (critical at the limit, warning while rising) and vram_pressure lose no frames.
	const Finding hotCritical = finding(kFindGpuHot, Severity::Critical, {kFixCoolGpu});
	const Finding hotRising = finding(kFindGpuHot, Severity::Warning, {kFixCoolGpu});
	CHECK(statusLevel({hotCritical}) == StatusLevel::Red);
	CHECK(statusText({hotCritical}) != lost);
	CHECK(std::string(statusText({hotCritical})).find("losing") == std::string::npos);
	CHECK(statusLevel({hotRising}) == StatusLevel::Amber);
	CHECK(statusText({hotRising}) != lost);
	CHECK(statusText({vramBrowsers()}) != lost);
	CHECK(std::string(statusText({hotCritical})) != statusText({hotRising}));
	// With a frame-losing finding beside them, the text says so.
	CHECK(statusText({hotCritical, networkDrop()}) == lost);
	CHECK(!losingFrames({hotCritical, vramBrowsers(), manyBrowsers()}));
	CHECK(losingFrames({manyBrowsers(), renderLag()}));
}

static void json()
{
	CHECK(latestJson(std::nullopt, {}) == R"({"facts":null,"findings":[]})");

	PcFacts f;
	f.gpuVendor = GpuVendor::Nvidia;
	f.gpuName = "NVIDIA GeForce RTX 5080";
	f.vramMB = 15977;
	f.cpuCores = 16;
	f.cpuThreads = 32;
	f.ramMB = 65000;
	f.encoders = {Encoder::NvencH264, Encoder::NvencAv1, Encoder::X264};
	const std::string j = latestJson(f, {renderLag()});
	CHECK(j == R"({"facts":{"gpuVendor":"nvidia","gpuName":"NVIDIA GeForce RTX 5080","vramMB":15977,)"
		   R"("cpuCores":16,"cpuThreads":32,"ramMB":65000,"encoders":["nvenc_h264","nvenc_av1","x264"]},)"
		   R"("findings":[{"id":"render_lag","severity":"warning","text":"Text for render_lag.",)"
		   R"("fixIds":["hide_optional_sources","lower_output_res","lower_fps"]}]})");

	// Escaping: quotes, backslash, control characters, valid UTF-8 kept, invalid bytes replaced. The expected \u
	// escapes are spelled with a doubled backslash in plain literals: MSVC turns \uXXXX into the character even inside
	// raw strings.
	CHECK(jsonString("a\"b\\c") == R"("a\"b\\c")");
	CHECK(jsonString("line\nnext\t\x01") == "\"line\\nnext\\t\\u0001\"");
	CHECK(jsonString("caf\xc3\xa9") == "\"caf\xc3\xa9\"");
	CHECK(jsonString("bad\xff\xc3") == "\"bad\\ufffd\\ufffd\"");
	CHECK(jsonString("\xe2\x82") == "\"\\ufffd\\ufffd\"");            // truncated 3-byte sequence
	CHECK(jsonString("\xc0\xaf") == "\"\\ufffd\\ufffd\"");            // overlong
	CHECK(jsonString("\xed\xa0\x80") == "\"\\ufffd\\ufffd\\ufffd\""); // surrogate
	CHECK(jsonString("\xf0\x9f\x98\x80") == "\"\xf0\x9f\x98\x80\"");  // emoji kept
	CHECK(jsonString(std::string("a\0b", 3)) == "\"a\\u0000b\"");
	PcFacts odd;
	odd.gpuName = "GPU \"x\"\n";
	CHECK(latestJson(odd, {}).find(R"("gpuName":"GPU \"x\"\n")") != std::string::npos);
	CHECK(latestJson(odd, {}).find(R"("encoders":[])") != std::string::npos);
}

int main()
{
	canApplyMatrix();
	ids();
	fixesForFindings();
	bitrate();
	resolution();
	fps();
	encoderSwitch();
	browser();
	notices();
	autoSteps();
	autoOneStepPer30s();
	autoOnlyWhileLive();
	autoRevertOrder();
	autoCleanInterrupted();
	autoStoppedCountsAsClean();
	autoDisableReverts();
	autoPossibleAndForget();
	autoStepSpacing();
	autoIgnoresInfo();
	autoNeverCapsBrowsers();
	frontendBusy();
	bitrateTexts();
	smokeGateRule();
	outputsStarting();
	status();
	json();
	return CHECK_RESULT();
}
