#pragma once

// When Veyra may rest although a source is shown. OBS counts a source in the program scene as shown day and night, also
// with the app in the tray, so "shown" alone kept Veyra's work and its graphics memory going for nobody. The bridge says
// what the app's picture is used for (proc certifried_app_use, certifried-bridge src/services/app-use.hpp):
//   goingOut  something takes it: a stream (also one being prepared), a recording, the replay buffer, the virtual camera
//             or another output
//   onScreen  a preview, a projector or a properties window can be seen on a screen
//
// With "Rest while nothing is live, recorded or on screen" on (the default):
//   - a shown source holds the capture only while the picture goes out or can be seen;
//   - "Keep Veyra running when hidden" holds it only while the picture goes out;
//   - both for a minute longer (or the source's own stop delay, if that is longer), so a look at another window changes
//     nothing. There is no such minute before the picture was used for the first time: an app that starts in the tray
//     starts nothing.
// With the setting off, or when the bridge does not say (known is false), the source's own settings decide alone.
// Times are milliseconds on the caller's steady clock. No libobs: tests/rest-gate-test.cpp.

#include "capture-arbiter.hpp"

#include <cstdint>

namespace cf::veyra {

struct AppUse {
	bool known = false;
	bool goingOut = false;
	bool onScreen = false;
};

class RestGate {
public:
	static constexpr int64_t kGraceMs = 60000;

	// Takes out of `want` (what the settings and OBS's show/hide ask for) what nobody would see.
	void apply(SourceWant &want, bool restAllowed, const AppUse &use, int64_t nowMs);
	// The last apply() took something out: the source would hold the capture if somebody saw it.
	bool resting() const { return resting_; }

private:
	static constexpr int64_t kNever = INT64_MIN / 2;
	int64_t lastOut_ = kNever;  // when the picture last went out
	int64_t lastUsed_ = kNever; // when it last went out or was on a screen
	bool resting_ = false;
};

} // namespace cf::veyra
