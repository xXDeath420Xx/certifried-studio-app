#include "findings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace cf::guard {

void TempHistory::add(double t, double temp)
{
	if (!std::isfinite(t) || !std::isfinite(temp) || temp <= 0.0 || temp > 150.0)
		return;
	if (!entries_.empty() && t < entries_.back().t)
		return;
	entries_.push_back({t, temp});
	while (!entries_.empty() && entries_.front().t < t - kSpanSeconds)
		entries_.pop_front();
	while (entries_.size() > kMaxEntries)
		entries_.pop_front();
}

std::optional<double> TempHistory::newest() const
{
	if (entries_.empty())
		return std::nullopt;
	return entries_.back().temp;
}

std::optional<double> TempHistory::minimum() const
{
	if (entries_.empty())
		return std::nullopt;
	double m = entries_.front().temp;
	for (const Entry &e : entries_)
		m = std::min(m, e.temp);
	return m;
}

std::optional<double> TempHistory::before(double seconds) const
{
	if (entries_.empty() || !std::isfinite(seconds) || seconds < 0.0)
		return std::nullopt;
	const double cutoff = entries_.back().t - seconds;
	for (auto it = entries_.rbegin(); it != entries_.rend(); ++it)
		if (it->t <= cutoff)
			return it->temp;
	return std::nullopt;
}

namespace {

// Never divides: lagged/total > 1% is lagged * 100 > total, and a zero total is "not met".
bool ratioAbove(uint64_t part, uint64_t total, double num, double den)
{
	if (total == 0)
		return false;
	return static_cast<double>(part) * den > static_cast<double>(total) * num;
}

bool enoughHits(const std::vector<const Sample *> &recent, bool (*cond)(const Sample &))
{
	size_t hits = 0;
	for (const Sample *s : recent)
		if (cond(*s))
			++hits;
	return hits >= kMinHits;
}

bool isFiniteNonNeg(double v)
{
	return std::isfinite(v) && v >= 0.0;
}

} // namespace

std::vector<Finding> analyze(const StatsWindow &window, const AnalyzeContext &ctx)
{
	std::vector<const Sample *> recent;
	const auto &all = window.samples();
	const size_t start = all.size() > kWindowSamples ? all.size() - kWindowSamples : 0;
	for (size_t i = start; i < all.size(); ++i)
		recent.push_back(&all[i]);

	std::vector<Finding> out;

	const bool renderLag = enoughHits(recent, [](const Sample &s) {
		return ratioAbove(s.renderLagged, s.renderTotal, 1.0, 100.0); // > 1 %
	});
	if (renderLag)
		out.push_back({kFindRenderLag, Severity::Warning,
			       "Frames are taking too long to render, so the picture stutters before it even reaches the encoder.",
			       {kFixLighterScenes, kFixLowerOutputResolution, kFixLowerFps}});

	if (enoughHits(recent, [](const Sample &s) {
		    return ratioAbove(s.encodeSkipped, s.encodeTotal, 1.0, 100.0); // > 1 %
	    }))
		out.push_back({kFindEncodeOverload, Severity::Critical,
			       "The encoder cannot keep up and is skipping frames.",
			       {kFixHardwareEncoder, kFixLowerOutputResolution, kFixLowerFps, kFixLowerBitrate}});

	if (enoughHits(recent, [](const Sample &s) {
		    return ratioAbove(s.netDropped, s.netTotal, 5.0, 1000.0); // > 0.5 %
	    }))
		out.push_back({kFindNetworkDrop, Severity::Warning,
			       "Frames are being dropped on the way to the stream server, which points to a weak or busy connection.",
			       {kFixCheckNetwork, kFixLowerBitrate}});

	// Needs the render_lag finding itself, not just a busy GPU sample.
	if (renderLag && enoughHits(recent, [](const Sample &s) { return s.gpuUtil && std::isfinite(*s.gpuUtil) && *s.gpuUtil >= 95.0; }))
		out.push_back({kFindGpuSaturated, Severity::Warning,
			       "The graphics card is fully loaded, and that is what is holding the frames back.",
			       {kFixLighterScenes, kFixLowerOutputResolution, kFixLowerFps}});

	if (enoughHits(recent, [](const Sample &s) {
		    return isFiniteNonNeg(s.vramUsedMB) && isFiniteNonNeg(s.vramBudgetMB) && s.vramBudgetMB > 0.0 &&
			   s.vramUsedMB * 10.0 >= s.vramBudgetMB * 9.0; // >= 90 %
	    }))
		out.push_back({kFindVramPressure, Severity::Warning,
			       "Video memory is almost full, which can make everything slow down at once.",
			       {kFixLighterScenes, kFixCloseBrowserSources}});

	// gpu_hot: the absolute limit needs 5 of 10 samples (Critical). The rise rule compares the newest reading with the
	// lowest of the last 10 minutes, but only near the limit and while still climbing (final review I2: idle to a normal
	// game load is no finding), and is a Warning.
	const double hotC = ctx.gpuVendor == GpuVendor::Nvidia ? kHotNvidiaC : kHotOtherC;
	size_t hotHits = 0;
	for (const Sample *s : recent)
		if (s->gpuTempC && std::isfinite(*s->gpuTempC) && *s->gpuTempC >= hotC)
			++hotHits;
	double rise = 0.0;
	bool rising = false;
	if (ctx.tempHistory) {
		const auto newest = ctx.tempHistory->newest();
		const auto lowest = ctx.tempHistory->minimum();
		const auto earlier = ctx.tempHistory->before(kHotClimbSeconds);
		if (newest && lowest && earlier && *newest >= hotC - kHotRiseNearC && *newest - *lowest >= kHotRiseC &&
		    *newest > *earlier) {
			rising = true;
			rise = *newest - *lowest;
		}
	}
	if (hotHits >= kMinHits) {
		char text[200];
		std::snprintf(text, sizeof text,
			      "The graphics card is running hot (%.0f C or more), so it may slow itself down.", hotC);
		out.push_back({kFindGpuHot, Severity::Critical, text, {kFixCoolGpu, kFixLowerOutputResolution, kFixLowerFps}});
	} else if (rising) {
		char text[200];
		std::snprintf(text, sizeof text,
			      "The graphics card has heated up by %.0f C in the last 10 minutes, is still climbing and is close "
			      "to its limit of %.0f C.",
			      rise, hotC);
		out.push_back({kFindGpuHot, Severity::Warning, text, {kFixCoolGpu, kFixLowerOutputResolution, kFixLowerFps}});
	}

	if (enoughHits(recent, [](const Sample &s) { return s.browserSourcesActive >= 4; }))
		out.push_back({kFindManyBrowserSources, Severity::Info,
			       "Four or more browser sources are running at once, and each one uses its own share of CPU and memory.",
			       {kFixCloseBrowserSources}});

	return out;
}

} // namespace cf::guard
