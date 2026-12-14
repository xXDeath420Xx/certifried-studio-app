#pragma once

// The "Veyra (enhanced capture)" source (Task 5.4): source type certifried_veyra_source, OBS_SOURCE_VIDEO |
// OBS_SOURCE_CUSTOM_DRAW. It draws headless Veyra's frames from the shared GPU textures (frame-reader.hpp) on OBS's own
// D3D11 device, and a dark status frame with plain text when there are none (header-check.hpp). Everything it says to
// the bridge and to headless Veyra goes through its worker (veyra-control.hpp).
//
//   - Shown (on program, in the preview or a projector: OBS's show/hide): Veyra is wanted and its capture started.
//     Hidden: stopped after the stop delay (10 s by default) unless "Keep Veyra running when hidden" is on; the process
//     itself quits after 5 minutes unused (the bridge's veyra-host.hpp).
//   - Its size is the header's (the frames Veyra publishes), else the last one known, else 1920x1080.
//   - The type is always listed; its properties say "Not available on this PC" when there is no Veyra install or no
//     supported path for the graphics card (control-rules.hpp gate), and warn when the performance guard's latest
//     window shows gpu_saturated or vram_pressure.

#include <obs-module.h>

#include <cstdint>
#include <string>
#include <vector>

namespace cf::veyra {

void registerVeyraSource();

// CF_SMOKE=1 only (plugin-main.cpp): every live source's numbers for the smoke vendor.
struct SourceSmoke {
	std::string name;
	uint32_t width = 0, height = 0;
	uint64_t framesCopied = 0, opens = 0;
	int openObjects = 0;
	std::string display, verdict, text;
};
std::vector<SourceSmoke> smokeSources();
// OBS's adapter LUID (render thread facts, 0 until a source rendered).
void smokeAdapter(uint32_t &low, int32_t &high);

} // namespace cf::veyra
