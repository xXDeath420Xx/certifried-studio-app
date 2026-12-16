#include "capture-rules.hpp"

#include "wake-core.hpp"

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

EndpointChoice endpointChoice(const std::string &endpointId)
{
	EndpointChoice c;
	if (endpointId == kCommunicationsEndpoint) {
		c.role = DefaultRole::Communications;
	} else if (!endpointId.empty() && endpointId != kDefaultEndpoint) {
		c.named = true;
	}
	return c;
}

CaptureRules::CaptureRules(bool chosenIsDefault)
	: chosenIsDefault_(chosenIsDefault),
	  current_(chosenIsDefault ? CaptureDevice::Default : CaptureDevice::Chosen)
{
}

CaptureDevice CaptureRules::current() const
{
	return current_;
}

std::int64_t CaptureRules::audioMs(const CaptureRun &run)
{
	return std::max<std::int64_t>(0, run.lastAudioMs - run.openedMs);
}

CaptureRetry CaptureRules::onFailure(CaptureFault fault, const CaptureRun &run)
{
	if (current_ == CaptureDevice::Chosen) {
		chosenMissing_ = fault == CaptureFault::Missing;
	}
	if (audioMs(run) >= kHealthyCaptureMs) {
		// It delivered audio for a while: whatever stopped it, start again from the first device.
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

bool CaptureRules::probeChosen() const
{
	return fallenBack() && chosenMissing_;
}

void CaptureRules::onChosenBack()
{
	if (chosenIsDefault_) {
		return;
	}
	current_ = CaptureDevice::Chosen;
	chosenMissing_ = false;
}

} // namespace cfwake
