#include "engine/backoff.hpp"

#include <array>

namespace cf {

namespace {

constexpr std::array<long long, 7> kStepsMs{1000, 2000, 4000, 8000, 16000, 30000, 60000};

SteadyClock orDefault(SteadyClock now)
{
	return now ? std::move(now) : SteadyClock([] { return std::chrono::steady_clock::now(); });
}

} // namespace

Backoff::Backoff(SteadyClock now) : now_(orDefault(std::move(now))) {}

void Backoff::started()
{
	hasStart_ = true;
	lastStart_ = now_();
}

std::chrono::milliseconds Backoff::next()
{
	if (hasStart_ && now_() - lastStart_ >= kHealthy) {
		step_ = 0;
	}
	hasStart_ = false; // healthy time counts from the next start only
	const auto delay = std::chrono::milliseconds(kStepsMs[step_]);
	if (step_ + 1 < kStepsMs.size()) {
		++step_;
	}
	return delay;
}

FailureWindow::FailureWindow(SteadyClock now) : now_(orDefault(std::move(now))) {}

bool FailureWindow::record()
{
	const auto t = now_();
	times_.push_back(t);
	while (!times_.empty() && t - times_.front() > kWindow) {
		times_.pop_front();
	}
	if (times_.size() < kFailures) {
		return false;
	}
	if (noticed_ && t - lastNotice_ <= kWindow) {
		return false;
	}
	noticed_ = true;
	lastNotice_ = t;
	return true;
}

} // namespace cf
