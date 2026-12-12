#pragma once

// PC voice commands' feedback tones (sound.tone {kind, sinkId, sinkLabel}, Task 2.10), the same shapes Electron
// Studio's hidden audio window plays for audio:pc-feedback (desktop/studio/src/renderer/audio.js PC_TONES):
//   done      one 880 Hz blip of 120 ms
//   confirm   two 660 Hz blips of 120 ms, the second starting 200 ms after the first (80 ms apart)
//   refused   one 220 Hz blip of 200 ms
// Each blip is a sine starting at phase 0, at 30 % gain, with a 5 ms linear fade in and a 5 ms linear fade out (audio.js:
// gain 0 at the start, linearRamp to 0.3 over 5 ms, held, then linearRamp to 0 over the last 5 ms). audio.js also starts
// a tone 10 ms after its AudioContext's current time (PC_LEAD), which only works around Web Audio scheduling; a rendered
// buffer needs no lead.
//
// No libobs, no Windows: unit tested in tests/tones-test.cpp.

#include <string>
#include <vector>

namespace cf {

enum class ToneKind { Done, Confirm, Refused };

struct ToneBlip {
	double hz;
	double at;  // seconds from the tone's start
	double dur; // seconds
};

constexpr double kToneGain = 0.3;
constexpr double kToneFade = 0.005;

// "done", "confirm" or "refused"; anything else is false.
bool parseToneKind(const std::string &name, ToneKind &kind);

const std::vector<ToneBlip> &toneBlips(ToneKind kind);

// The whole tone as mono float samples at `rate` (8000..384000; out of range is clamped): from 0 to the end of its last
// blip, silent between blips.
std::vector<float> renderTone(ToneKind kind, int rate);

} // namespace cf
