#include "capture-rules.hpp"

#include <algorithm>

namespace cfwake {

namespace {

// The chosen endpoint is retried this many times before the default device stands in.
constexpr int kChosenRetries = 2;

// 1 s, 2 s, 4 s, ... capped at kRetryMaxMs; step 0 is the first retry.
std::int64_t backoffMs(int step)
{
	std::int64_t ms = kRetryMinMs;
	for (int i = 0; i < step && ms < kRetryMaxMs; ++i) {
		ms *= 2;
	}
	return std::clamp<std::int64_t>(ms, kRetryMinMs, kRetryMaxMs);
}

} // namespace

CaptureRules::CaptureRules(bool chosenIsDefault)
	: chosenIsDefault_(chosenIsDefault),
	  current_(chosenIsDefault ? CaptureDevice::Default : CaptureDevice::Chosen)
{
}

CaptureDevice CaptureRules::current() const
{
	return current_;
}

CaptureRetry CaptureRules::onFailure(std::int64_t ranMs)
{
	if (ranMs >= kHealthyCaptureMs) {
		// It worked for a while: whatever stopped it, start again from the first device.
		failures_ = 0;
		current_ = chosenIsDefault_ ? CaptureDevice::Default : CaptureDevice::Chosen;
	}
	if (failures_ < 1000) {
		++failures_;
	}
	if (chosenIsDefault_) {
		current_ = CaptureDevice::Default;
		return {current_, backoffMs(failures_ - 1)};
	}
	if (failures_ <= kChosenRetries) {
		// The same endpoint after 1 s, then 2 s.
		current_ = CaptureDevice::Chosen;
		return {current_, backoffMs(failures_ - 1)};
	}
	// Then the default device (after 1 s), then 2 s, 4 s, ... up to 30 s.
	current_ = CaptureDevice::Default;
	return {current_, backoffMs(failures_ - kChosenRetries - 1)};
}

bool CaptureRules::fallenBack() const
{
	return !chosenIsDefault_ && current_ == CaptureDevice::Default;
}

void CaptureRules::onChosenBack()
{
	failures_ = 0;
	current_ = chosenIsDefault_ ? CaptureDevice::Default : CaptureDevice::Chosen;
}

} // namespace cfwake
