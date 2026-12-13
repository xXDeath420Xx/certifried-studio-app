#pragma once

// "May the video settings and the outputs be rebuilt now?" (Task 3.3 fix round 1). Header-only, so the performance
// guard (its core unit tests and its not-live fixes) and the frontend's certifried_reset_outputs proc (build rule G01,
// included by a relative path through rule G02) apply the very same rule. No libobs, no Qt.
//
// Busy, when any of these holds:
//   - the frontend says an output runs (streaming, recording, replay buffer, virtual camera);
//   - any libobs output is active or reconnecting (obs_output_active() covers both), which also catches outputs the
//     frontend does not own (plugins);
//   - an output is starting: from OBS_FRONTEND_EVENT_STREAMING_STARTING / RECORDING_STARTING /
//     REPLAY_BUFFER_STARTING until the matching STARTED or STOPPED. A stream is not "active" in libobs or the frontend
//     until it has connected, which can take many seconds on a bad link; rebuilding the outputs in that window would
//     destroy the starting stream. The frontend sends no STOPPED when the start fails at once (for example
//     outputHandler->StartStreaming returns false), so a start that never ends counts as over after
//     kStartingMaxSeconds instead of blocking forever.

#include <chrono>

namespace cf {

enum class OutputKind { Stream = 0, Record = 1, Replay = 2, VirtualCam = 3 };
enum class OutputPhase { Starting, Started, Stopped };

class OutputBusy {
public:
	static constexpr double kStartingMaxSeconds = 120.0;
	static constexpr int kKinds = 4;

	// A frontend start/stop event for one kind of output, at a monotonic time in seconds.
	void note(OutputKind kind, OutputPhase phase, double now)
	{
		const int i = static_cast<int>(kind);
		if (i < 0 || i >= kKinds) {
			return;
		}
		startingSince_[i] = phase == OutputPhase::Starting ? now : -1.0;
	}

	// An output started and has not yet reported STARTED or STOPPED (and the start is not older than the bound).
	bool starting(double now) const
	{
		for (double since : startingSince_) {
			if (since >= 0.0 && now >= since && now - since < kStartingMaxSeconds) {
				return true;
			}
		}
		return false;
	}

	// The shared rule. frontendActive: the frontend's own "an output runs"; anyOutputActive: some libobs output is
	// active or reconnecting.
	bool busy(bool frontendActive, bool anyOutputActive, double now) const
	{
		return frontendActive || anyOutputActive || starting(now);
	}

	static double monotonicSeconds()
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

private:
	double startingSince_[kKinds] = {-1.0, -1.0, -1.0, -1.0};
};

#ifdef CF_OUTPUT_BUSY_FRONTEND
// The frontend events that start and stop outputs (needs obs-frontend-api.h included before this header). Returns
// false for any other event.
inline bool noteFrontendEvent(OutputBusy &busy, enum obs_frontend_event event, double now)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_STREAMING_STARTING:
		busy.note(OutputKind::Stream, OutputPhase::Starting, now);
		return true;
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		busy.note(OutputKind::Stream, OutputPhase::Started, now);
		return true;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		busy.note(OutputKind::Stream, OutputPhase::Stopped, now);
		return true;
	case OBS_FRONTEND_EVENT_RECORDING_STARTING:
		busy.note(OutputKind::Record, OutputPhase::Starting, now);
		return true;
	case OBS_FRONTEND_EVENT_RECORDING_STARTED:
		busy.note(OutputKind::Record, OutputPhase::Started, now);
		return true;
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
		busy.note(OutputKind::Record, OutputPhase::Stopped, now);
		return true;
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTING:
		busy.note(OutputKind::Replay, OutputPhase::Starting, now);
		return true;
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED:
		busy.note(OutputKind::Replay, OutputPhase::Started, now);
		return true;
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
		busy.note(OutputKind::Replay, OutputPhase::Stopped, now);
		return true;
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STARTED:
		busy.note(OutputKind::VirtualCam, OutputPhase::Started, now);
		return true;
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STOPPED:
		busy.note(OutputKind::VirtualCam, OutputPhase::Stopped, now);
		return true;
	default:
		return false;
	}
}
#endif

} // namespace cf
