#include "rest-gate.hpp"

#include <algorithm>

namespace cf::veyra {

void RestGate::apply(SourceWant &want, bool restAllowed, const AppUse &use, int64_t nowMs)
{
	if (use.goingOut) {
		lastOut_ = nowMs;
	}
	if (use.goingOut || use.onScreen) {
		lastUsed_ = nowMs;
	}
	resting_ = false;
	if (!restAllowed || !use.known) {
		return;
	}
	const int64_t grace = std::max(kGraceMs, want.stopDelayMs);
	const bool out = nowMs - lastOut_ < grace;
	const bool used = nowMs - lastUsed_ < grace;
	const bool wanted = want.showing || want.keepRunning;
	want.showing = want.showing && used;
	want.keepRunning = want.keepRunning && out;
	resting_ = wanted && !want.showing && !want.keepRunning;
}

} // namespace cf::veyra
