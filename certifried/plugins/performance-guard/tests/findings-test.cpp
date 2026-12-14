// Findings (Task 3.1): per finding the threshold, the 5-of-10 rule, a no-false-positive case, zero denominators, and
// the 10-minute temperature history.

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <string>

#include "check.hpp"
#include "findings.hpp"

using namespace cf::guard;

using Mut = std::function<void(Sample &)>;

// A healthy second: 60 frames, nothing wrong.
static Sample healthy()
{
	Sample s;
	s.renderTotal = 6000;
	s.encodeTotal = 6000;
	s.netTotal = 6000;
	s.avgFrameTimeNs = 4000000;
	s.frameIntervalNs = 16666666;
	s.gpuUtil = 40.0;
	s.gpuTempC = 60.0;
	s.vramUsedMB = 4000;
	s.vramBudgetMB = 10000;
	s.browserSourcesActive = 1;
	return s;
}

// 10 samples; the first `bad` of them get `mut` applied.
static StatsWindow window(size_t bad, const Mut &mut)
{
	StatsWindow w;
	for (size_t i = 0; i < kWindowSamples; ++i) {
		Sample s = healthy();
		if (i < bad)
			mut(s);
		w.push(s);
	}
	return w;
}

static const Finding *find(const std::vector<Finding> &fs, const char *id)
{
	for (const Finding &f : fs)
		if (f.id == id)
			return &f;
	return nullptr;
}

static bool has(const StatsWindow &w, const char *id, const AnalyzeContext &ctx = {})
{
	return find(analyze(w, ctx), id) != nullptr;
}

// The shared shape of the threshold checks: fires at 5 bad samples, not at 4, not when every sample is healthy.
static void fiveOfTen(const char *id, const Mut &mut, const AnalyzeContext &ctx = {})
{
	CHECK(!has(window(0, mut), id, ctx));
	CHECK(!has(window(4, mut), id, ctx));
	CHECK(has(window(5, mut), id, ctx));
	CHECK(has(window(10, mut), id, ctx));
}

static void healthyIsQuiet()
{
	CHECK(analyze(StatsWindow{}).empty());
	CHECK(analyze(window(0, [](Sample &) {})).empty());
}

static void renderLag()
{
	fiveOfTen(kFindRenderLag, [](Sample &s) { s.renderLagged = 61; }); // 61 / 6000 = 1.02 %
	CHECK(!has(window(10, [](Sample &s) { s.renderLagged = 60; }), kFindRenderLag)); // exactly 1 % is not "above"
	CHECK(!has(window(10, [](Sample &s) { s.renderLagged = 0; }), kFindRenderLag));
	// Zero total is "not met", never a division.
	CHECK(!has(window(10, [](Sample &s) { s.renderTotal = 0; s.renderLagged = 5; }), kFindRenderLag));
	const auto fs = analyze(window(10, [](Sample &s) { s.renderLagged = 200; }));
	const Finding *f = find(fs, kFindRenderLag);
	CHECK(f && f->severity == Severity::Warning && !f->text.empty() && f->text.back() == '.' && !f->fixIds.empty());
}

static void encodeOverload()
{
	fiveOfTen(kFindEncodeOverload, [](Sample &s) { s.encodeSkipped = 61; });
	CHECK(!has(window(10, [](Sample &s) { s.encodeSkipped = 60; }), kFindEncodeOverload));
	CHECK(!has(window(10, [](Sample &s) { s.encodeTotal = 0; s.encodeSkipped = 9; }), kFindEncodeOverload));
	// Render lag alone does not imply encode overload and vice versa.
	CHECK(!has(window(10, [](Sample &s) { s.renderLagged = 600; }), kFindEncodeOverload));
	CHECK(!has(window(10, [](Sample &s) { s.encodeSkipped = 600; }), kFindRenderLag));
}

static void networkDrop()
{
	fiveOfTen(kFindNetworkDrop, [](Sample &s) { s.netDropped = 31; }); // 31 / 6000 = 0.517 %
	CHECK(!has(window(10, [](Sample &s) { s.netDropped = 30; }), kFindNetworkDrop)); // exactly 0.5 %
	CHECK(has(window(10, [](Sample &s) { s.netDropped = 31; s.netTotal = 6000; }), kFindNetworkDrop));
	// 0.9 % would be over the network threshold but under the 1 % ones.
	const auto fs = analyze(window(10, [](Sample &s) { s.netDropped = 54; }));
	CHECK(find(fs, kFindNetworkDrop) && !find(fs, kFindRenderLag) && !find(fs, kFindEncodeOverload));
	CHECK(!has(window(10, [](Sample &s) { s.netTotal = 0; s.netDropped = 3; }), kFindNetworkDrop));
}

static void gpuSaturated()
{
	const Mut lag = [](Sample &s) { s.renderLagged = 600; };
	const Mut busy = [](Sample &s) { s.gpuUtil = 95.0; };
	// Busy GPU without render lag: no finding (a GPU at 100 % that keeps up is fine).
	CHECK(!has(window(10, busy), kFindGpuSaturated));
	// Render lag without a busy GPU: render_lag only.
	CHECK(!has(window(10, lag), kFindGpuSaturated));
	// Both, on different samples of the window: the finding result for render_lag counts, not per-sample coincidence.
	StatsWindow w;
	for (size_t i = 0; i < kWindowSamples; ++i) {
		Sample s = healthy();
		if (i < 5)
			lag(s);
		else
			busy(s);
		w.push(s);
	}
	CHECK(has(w, kFindRenderLag) && has(w, kFindGpuSaturated));
	// Both together.
	const Mut both = [](Sample &s) { s.renderLagged = 600; s.gpuUtil = 99.0; };
	CHECK(has(window(10, both), kFindGpuSaturated));
	// 5-of-10 on the utilisation, with render_lag present.
	StatsWindow w5;
	for (size_t i = 0; i < kWindowSamples; ++i) {
		Sample s = healthy();
		lag(s);
		if (i < 5)
			busy(s);
		w5.push(s);
	}
	CHECK(has(w5, kFindGpuSaturated));
	StatsWindow w4;
	for (size_t i = 0; i < kWindowSamples; ++i) {
		Sample s = healthy();
		lag(s);
		if (i < 4)
			busy(s);
		w4.push(s);
	}
	CHECK(!has(w4, kFindGpuSaturated));
	// 94.9 % is under the threshold; an unknown reading never counts.
	CHECK(!has(window(10, [](Sample &s) { s.renderLagged = 600; s.gpuUtil = 94.9; }), kFindGpuSaturated));
	CHECK(!has(window(10, [](Sample &s) { s.renderLagged = 600; s.gpuUtil = std::nullopt; }), kFindGpuSaturated));
}

static void vramPressure()
{
	fiveOfTen(kFindVramPressure, [](Sample &s) { s.vramUsedMB = 9000; }); // exactly 90 % counts (>=)
	CHECK(!has(window(10, [](Sample &s) { s.vramUsedMB = 8999; }), kFindVramPressure));
	CHECK(has(window(10, [](Sample &s) { s.vramUsedMB = 12000; }), kFindVramPressure)); // over budget
	// Unknown budget (0) is "not met".
	CHECK(!has(window(10, [](Sample &s) { s.vramBudgetMB = 0; s.vramUsedMB = 5000; }), kFindVramPressure));
	CHECK(!has(window(10, [](Sample &s) { s.vramBudgetMB = std::nan(""); }), kFindVramPressure));
}

static void gpuHotAbsolute()
{
	AnalyzeContext nv;
	nv.gpuVendor = GpuVendor::Nvidia;
	AnalyzeContext amd;
	amd.gpuVendor = GpuVendor::Amd;
	AnalyzeContext other;
	other.gpuVendor = GpuVendor::Other;

	fiveOfTen(kFindGpuHot, [](Sample &s) { s.gpuTempC = 83.0; }, nv);
	CHECK(!has(window(10, [](Sample &s) { s.gpuTempC = 82.9; }), kFindGpuHot, nv));
	// 83..89 is only hot on NVIDIA.
	CHECK(!has(window(10, [](Sample &s) { s.gpuTempC = 85.0; }), kFindGpuHot, amd));
	CHECK(!has(window(10, [](Sample &s) { s.gpuTempC = 85.0; }), kFindGpuHot, other));
	CHECK(!has(window(10, [](Sample &s) { s.gpuTempC = 89.9; }), kFindGpuHot, amd));
	fiveOfTen(kFindGpuHot, [](Sample &s) { s.gpuTempC = 90.0; }, amd);
	fiveOfTen(kFindGpuHot, [](Sample &s) { s.gpuTempC = 90.0; }, other);
	CHECK(has(window(10, [](Sample &s) { s.gpuTempC = 90.0; }), kFindGpuHot)); // default context is "other"
	// No reading is not hot.
	CHECK(!has(window(10, [](Sample &s) { s.gpuTempC = std::nullopt; }), kFindGpuHot, nv));
	CHECK(!has(window(10, [](Sample &s) { s.gpuTempC = std::nan(""); }), kFindGpuHot, nv));
	const auto fs = analyze(window(10, [](Sample &s) { s.gpuTempC = 88.0; }), nv);
	const Finding *f = find(fs, kFindGpuHot);
	CHECK(f && f->severity == Severity::Critical && !f->fixIds.empty());
}

static void gpuHotRise()
{
	AnalyzeContext ctx;
	ctx.gpuVendor = GpuVendor::Nvidia;
	const StatsWindow calm = window(0, [](Sample &) {}); // 60 C in the window: below every absolute limit

	// Near the limit (83 C on NVIDIA): 66 C for most of 10 minutes, then climbing to 74 C in the last minute and a half:
	// a rise of 8 C, within 10 C of the limit and still climbing. A warning, not a critical.
	TempHistory h;
	for (int t = 0; t < 600; ++t)
		h.add(t, t < 510 ? 66.0 : 66.0 + (t - 510) * 8.0 / 89.0);
	ctx.tempHistory = &h;
	CHECK(h.newest() && *h.newest() == 74.0 && h.minimum() && *h.minimum() == 66.0);
	CHECK(h.before(60.0) && *h.before(60.0) < 74.0);
	const auto risen = analyze(calm, ctx);
	const Finding *f = find(risen, kFindGpuHot);
	CHECK(f && f->text.find("by 8 C") != std::string::npos && f->text.find("83 C") != std::string::npos);
	CHECK(f && f->severity == Severity::Warning);

	// 7.9 C is not enough.
	TempHistory h2;
	for (int t = 0; t < 600; ++t)
		h2.add(t, t < 510 ? 66.0 : 66.0 + (t - 510) * 7.9 / 89.0);
	ctx.tempHistory = &h2;
	CHECK(!has(calm, kFindGpuHot, ctx));

	// Final review I2: a GPU warming from idle (31 C, the owner's RTX 5080) to a normal game load (68 C) within a
	// minute is no finding at all, at any point of the warm-up: it rose 37 C, but it is far from the limit.
	TempHistory warm;
	for (int t = 0; t < 600; ++t) {
		warm.add(t, t < 300 ? 31.0 : std::min(68.0, 31.0 + (t - 300) * 37.0 / 60.0));
		ctx.tempHistory = &warm;
		CHECK(!has(calm, kFindGpuHot, ctx));
	}
	// Game load, 72 C: rose 41 C and within 11 C of the limit, still no finding (not near enough).
	TempHistory load;
	for (int t = 0; t < 600; ++t)
		load.add(t, t < 300 ? 31.0 : std::min(72.0, 31.0 + (t - 300) * 41.0 / 60.0));
	ctx.tempHistory = &load;
	CHECK(!has(calm, kFindGpuHot, ctx));

	// Near the limit after a big rise but no longer climbing (flat for the last minute): no finding from the rise rule.
	TempHistory plateau;
	for (int t = 0; t < 600; ++t)
		plateau.add(t, t < 300 ? 31.0 : std::min(78.0, 31.0 + (t - 300) * 47.0 / 60.0));
	ctx.tempHistory = &plateau;
	CHECK(!has(calm, kFindGpuHot, ctx));
	// ...and while it was still climbing near the limit, it was a finding.
	TempHistory climbing;
	for (int t = 0; t < 600; ++t)
		climbing.add(t, t < 300 ? 31.0 : 31.0 + (t - 300) * 47.0 / 300.0); // reaches 78 C at the end
	ctx.tempHistory = &climbing;
	CHECK(has(calm, kFindGpuHot, ctx));
	// A history shorter than the climb window cannot say it is still climbing.
	TempHistory brief;
	for (int t = 0; t < 30; ++t)
		brief.add(t, 66.0 + t * 0.3);
	CHECK(!brief.before(60.0));
	ctx.tempHistory = &brief;
	CHECK(!has(calm, kFindGpuHot, ctx));

	// A temperature that rose and fell back inside the window: newest is what counts.
	TempHistory h3;
	for (int t = 0; t < 600; ++t)
		h3.add(t, t < 300 ? 66.0 : (t < 400 ? 80.0 : 68.0));
	ctx.tempHistory = &h3;
	CHECK(!has(calm, kFindGpuHot, ctx));

	// The minimum is over the last 10 minutes only: a cold reading from 20 minutes ago has aged out.
	TempHistory h4;
	h4.add(0, 40.0);
	for (int t = 1200; t < 1800; ++t)
		h4.add(t, 74.0 + (t - 1200) * 0.001);
	CHECK(h4.minimum() && *h4.minimum() == 74.0);
	ctx.tempHistory = &h4;
	CHECK(!has(calm, kFindGpuHot, ctx));

	// Without a history the rise rule is simply not evaluated.
	ctx.tempHistory = nullptr;
	CHECK(!has(calm, kFindGpuHot, ctx));
	// An empty history is fine too.
	TempHistory empty;
	ctx.tempHistory = &empty;
	CHECK(!has(calm, kFindGpuHot, ctx));
	CHECK(!empty.before(60.0));

	// The absolute rule still works with a flat history, and a rise needs no help from the 10 s window. At the limit
	// it is critical, even while also rising.
	TempHistory flat;
	for (int t = 0; t < 600; ++t)
		flat.add(t, 90.0);
	ctx.tempHistory = &flat;
	CHECK(!has(calm, kFindGpuHot, ctx));
	CHECK(has(window(5, [](Sample &s) { s.gpuTempC = 84.0; }), kFindGpuHot, ctx));
	ctx.tempHistory = &climbing;
	const auto both = analyze(window(10, [](Sample &s) { s.gpuTempC = 84.0; }), ctx);
	const Finding *hot = find(both, kFindGpuHot);
	CHECK(hot && hot->severity == Severity::Critical && hot->text.find("running hot") != std::string::npos);
	size_t hotCount = 0;
	for (const Finding &x : both)
		hotCount += x.id == kFindGpuHot ? 1 : 0;
	CHECK(hotCount == 1);
}

static void tempHistoryBounds()
{
	TempHistory h;
	h.add(std::nan(""), 60.0);
	h.add(1.0, std::nan(""));
	h.add(1.0, -5.0);
	h.add(1.0, 0.0);
	h.add(1.0, 400.0);
	h.add(std::numeric_limits<double>::infinity(), 60.0);
	CHECK(h.size() == 0);
	h.add(10.0, 60.0);
	h.add(5.0, 99.0); // goes backwards: ignored
	CHECK(h.size() == 1 && *h.newest() == 60.0);
	// A flood faster than 1 Hz stays bounded.
	for (int i = 0; i < 100000; ++i)
		h.add(20.0 + i * 0.0001, 61.0);
	CHECK(h.size() <= TempHistory::kMaxEntries);
	h.clear();
	CHECK(h.size() == 0 && !h.newest() && !h.minimum());
}

static void manyBrowserSources()
{
	fiveOfTen(kFindManyBrowserSources, [](Sample &s) { s.browserSourcesActive = 4; });
	CHECK(!has(window(10, [](Sample &s) { s.browserSourcesActive = 3; }), kFindManyBrowserSources));
	CHECK(!has(window(10, [](Sample &s) { s.browserSourcesActive = 0; }), kFindManyBrowserSources));
}

static void windowRules()
{
	// The window keeps 10 samples; old bad samples roll out and stop counting.
	StatsWindow w;
	for (int i = 0; i < 10; ++i) {
		Sample s = healthy();
		s.encodeSkipped = 600;
		w.push(s);
	}
	CHECK(has(w, kFindEncodeOverload));
	for (int i = 0; i < 6; ++i)
		w.push(healthy());
	CHECK(w.samples().size() == kWindowSamples);
	CHECK(!has(w, kFindEncodeOverload)); // 4 bad samples left
	// A short window still needs 5 hits.
	StatsWindow shortW;
	for (int i = 0; i < 4; ++i) {
		Sample s = healthy();
		s.browserSourcesActive = 9;
		shortW.push(s);
	}
	CHECK(!has(shortW, kFindManyBrowserSources));
	shortW.push([] { Sample s = healthy(); s.browserSourcesActive = 9; return s; }());
	CHECK(has(shortW, kFindManyBrowserSources));
	// The window never grows without bound.
	for (int i = 0; i < 100000; ++i)
		w.push(healthy());
	CHECK(w.samples().size() == kWindowSamples);
}

static void orderAndShape()
{
	const auto fs = analyze(window(10, [](Sample &s) {
		s.renderLagged = 600;
		s.encodeSkipped = 600;
		s.netDropped = 600;
		s.gpuUtil = 99.0;
		s.vramUsedMB = 9500;
		s.gpuTempC = 95.0;
		s.browserSourcesActive = 6;
	}));
	const char *expect[] = {kFindRenderLag,   kFindEncodeOverload, kFindNetworkDrop,        kFindGpuSaturated,
				kFindVramPressure, kFindGpuHot,         kFindManyBrowserSources};
	CHECK(fs.size() == 7);
	for (size_t i = 0; i < fs.size() && i < 7; ++i) {
		CHECK(fs[i].id == expect[i]);
		CHECK(!fs[i].text.empty() && fs[i].text.back() == '.');
		CHECK(!fs[i].fixIds.empty());
	}
	CHECK(std::string(severityId(Severity::Critical)) == "critical");
}

int main()
{
	healthyIsQuiet();
	renderLag();
	encodeOverload();
	networkDrop();
	gpuSaturated();
	vramPressure();
	gpuHotAbsolute();
	gpuHotRise();
	tempHistoryBounds();
	manyBrowserSources();
	windowRules();
	orderAndShape();
	return CHECK_RESULT();
}
