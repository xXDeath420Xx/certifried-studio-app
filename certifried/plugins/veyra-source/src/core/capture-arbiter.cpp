#include "capture-arbiter.hpp"

#include <algorithm>

namespace cf::veyra {

bool CaptureArbiter::holdsNow(const Source &s, int64_t nowMs)
{
	const SourceWant &w = s.want;
	return w.showing || w.keepRunning || (w.hiddenAt >= 0 && nowMs - w.hiddenAt < w.stopDelayMs);
}

// holdSince follows holding: set when a source starts holding, cleared when it stops (so a source shown again within
// its delay keeps its place).
void CaptureArbiter::refresh(int64_t nowMs)
{
	for (Source &s : sources_) {
		if (!holdsNow(s, nowMs)) {
			s.holdSince = -1;
		} else if (s.holdSince < 0) {
			s.holdSince = nowMs;
		}
	}
}

const CaptureArbiter::Source *CaptureArbiter::ownerLocked() const
{
	const Source *best = nullptr;
	for (const Source &s : sources_) {
		if (s.holdSince < 0) {
			continue;
		}
		if (!best || s.holdSince < best->holdSince || (s.holdSince == best->holdSince && s.id < best->id)) {
			best = &s;
		}
	}
	return best;
}

int CaptureArbiter::add()
{
	std::lock_guard<std::mutex> lock(mutex_);
	Source s;
	s.id = nextId_++;
	sources_.push_back(s);
	return s.id;
}

void CaptureArbiter::remove(int id)
{
	std::lock_guard<std::mutex> lock(mutex_);
	sources_.erase(std::remove_if(sources_.begin(), sources_.end(), [id](const Source &s) { return s.id == id; }),
		       sources_.end());
	if (claimBy_ == id) {
		claimBy_ = 0;
	}
}

void CaptureArbiter::update(int id, const SourceWant &want)
{
	std::lock_guard<std::mutex> lock(mutex_);
	for (Source &s : sources_) {
		if (s.id == id) {
			s.want = want;
		}
	}
}

bool CaptureArbiter::holds(int id, int64_t nowMs)
{
	std::lock_guard<std::mutex> lock(mutex_);
	refresh(nowMs);
	for (const Source &s : sources_) {
		if (s.id == id) {
			return s.holdSince >= 0;
		}
	}
	return false;
}

bool CaptureArbiter::owner(int id, int64_t nowMs)
{
	std::lock_guard<std::mutex> lock(mutex_);
	refresh(nowMs);
	const Source *o = ownerLocked();
	return o && o->id == id;
}

std::string CaptureArbiter::sharedNote(int id, int64_t nowMs)
{
	std::lock_guard<std::mutex> lock(mutex_);
	refresh(nowMs);
	const Source *o = ownerLocked();
	for (const Source &s : sources_) {
		if (s.id == id && o && o->id != id && s.holdSince >= 0 &&
		    (s.want.device != o->want.device || s.want.preset != o->want.preset)) {
			return "Another Veyra source was shown first and uses its own capture device or preset. This source "
			       "shows that capture until the other one is hidden.";
		}
	}
	return {};
}

std::string CaptureArbiter::refused() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return refused_;
}

CapturePlan CaptureArbiter::next(int id, const std::string &session, const std::optional<VeyraStatus> &status,
				 int64_t nowMs)
{
	std::lock_guard<std::mutex> lock(mutex_);
	CapturePlan plan;
	if (session != session_) {
		// Another veyra-headless process: nothing was started in it yet.
		session_ = session;
		started_ = stopped_ = false;
		sentDevice_.clear();
		sentPreset_.clear();
		lastStart_ = INT64_MIN / 2;
		claimBy_ = 0;
		refused_.clear();
	}
	if (claimBy_ && nowMs - claimAt_ < kClaimLapseMs) {
		return plan; // a request is on its way
	}
	refresh(nowMs);
	const Source *o = ownerLocked();
	if (!o) {
		// Nobody holds it: one /stop, by whoever asks first.
		if (started_ && !stopped_) {
			plan.kind = CapturePlan::Kind::Stop;
		}
	} else if (o->id == id) {
		const SourceWant &w = o->want;
		const bool running = status && status->state == VeyraState::Running;
		if (!started_ && !stopped_ && w.device.empty() && w.preset.empty() && status &&
		    (status->state == VeyraState::Starting || running || status->state == VeyraState::DeviceBusy)) {
			// Right after launch Veyra resumes its last capture by itself (autoResume), or waits for its window to
			// close: with nothing chosen that is what the owner asks for, so it is not restarted.
			started_ = true;
			sentDevice_.clear();
			sentPreset_.clear();
			return plan;
		}
		const bool idleAgain = started_ && status &&
				       (status->state == VeyraState::Idle ||
					(status->state == VeyraState::Error && status->errorCode != "runtime_missing")) &&
				       nowMs - lastStart_ >= kRestartEveryMs;
		if (!started_ || stopped_ || w.device != sentDevice_ || idleAgain) {
			plan.kind = CapturePlan::Kind::Start;
			plan.device = w.device;
			plan.preset = w.preset;
		} else if (w.preset != sentPreset_) {
			if (running && !w.preset.empty()) {
				plan.kind = CapturePlan::Kind::Preset;
				plan.preset = w.preset;
			} else {
				plan.kind = CapturePlan::Kind::Start;
				plan.device = w.device;
				plan.preset = w.preset;
			}
		}
	}
	if (plan.kind != CapturePlan::Kind::Nothing) {
		claimBy_ = id;
		claimAt_ = nowMs;
	}
	return plan;
}

void CaptureArbiter::done(int id, const CapturePlan &plan, bool answered, int httpStatus, const StartAnswer &outcome,
			  int64_t nowMs)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (claimBy_ == id) {
		claimBy_ = 0;
	}
	switch (plan.kind) {
	case CapturePlan::Kind::Start:
		lastStart_ = nowMs;
		if (outcome.outcome == StartOutcome::Accepted || outcome.outcome == StartOutcome::Refused ||
		    outcome.outcome == StartOutcome::RuntimeMissing) {
			started_ = true;
			stopped_ = false;
			sentDevice_ = plan.device;
			sentPreset_ = plan.preset;
			refused_ = outcome.outcome == StartOutcome::Refused
					   ? (outcome.message.empty() ? outcome.code : outcome.message)
					   : std::string();
		} else {
			lastStart_ = INT64_MIN / 2; // busy or no answer: the next round tries again
		}
		break;
	case CapturePlan::Kind::Preset:
		if (answered) {
			sentPreset_ = plan.preset;
			refused_ = outcome.outcome == StartOutcome::Refused
					   ? (outcome.message.empty() ? outcome.code : outcome.message)
					   : std::string();
		}
		break;
	case CapturePlan::Kind::Stop:
		if (answered && httpStatus == 200) {
			stopped_ = true;
			started_ = false;
		}
		break;
	case CapturePlan::Kind::Nothing:
		break;
	}
}

} // namespace cf::veyra
