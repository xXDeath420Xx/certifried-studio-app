#pragma once

// The encoders this PC can use (Task 3.2): every video encoder type OBS registered (obs_enum_encoder_types), mapped to
// the guard's set (classifyEncoder), and a test-create of each hardware encoder with a minimal config.
//
// What the test-create proves: OBS's hardware encoder plugins already check the hardware before they register a type
// (obs-nvenc, obs-ffmpeg's AMF and obs-qsv11 run their test programs at load), so a registered type means the driver
// was there at start. obs_video_encoder_create() then builds the encoder object and its defaults without opening a
// hardware session (libobs only does that when an output starts it), so it is cheap, takes no NVENC session, and is
// released at once. It is skipped while any output is active anyway, and the types found are reported untested.

#include <cstdint>
#include <set>

#include "pc-facts.hpp"

namespace cf::guard {

struct EncoderProbe {
	std::set<Encoder> encoders;
	uint32_t tested = 0;  // hardware encoders test-created
	uint32_t failed = 0;  // of those, how many could not be created (left out of `encoders`)
	bool skipped = false; // an output was active: nothing was created
};

// Any thread but OBS's graphics thread. Never throws.
EncoderProbe probeEncoders();

// True when any OBS output (stream, recording, replay buffer, virtual camera, plugin outputs) is active.
bool anyOutputActive();

} // namespace cf::guard
