#pragma once

// Quality tier table and recommendation (Task 3.1). Pure: PcFacts in, Recommendation out.
//
//   Tier 4: VRAM >= 10 GB and a hardware AV1 or HEVC encoder.
//   Tier 3: VRAM >= 6 GB and any hardware encoder.
//   Tier 2: any hardware encoder.
//   Tier 1: x264 only (also when the list of encoders is empty: x264 is always there in OBS).
//
// "GB" is decimal here (6000 MB / 10000 MB): probes report a "6 GB" or "10 GB" card as 6144/10240 (NVML) or a few
// hundred MB less (DXGI's dedicated figure), and the cut must not drop such a card a tier.

#include <cstdint>
#include <string>
#include <vector>

#include "pc-facts.hpp"

namespace cf::guard {

inline constexpr uint32_t kTier3VramMB = 6000;
inline constexpr uint32_t kTier4VramMB = 10000;

enum class DownscaleFilter { Bicubic, Lanczos };

inline const char *filterId(DownscaleFilter f)
{
	return f == DownscaleFilter::Lanczos ? "lanczos" : "bicubic";
}

struct Recommendation {
	int tier = 1; // 1..4
	Encoder encoder = Encoder::X264;
	uint32_t canvasWidth = 1280, canvasHeight = 720;
	uint32_t outputWidth = 1280, outputHeight = 720;
	uint32_t fps = 30;
	DownscaleFilter downscaleFilter = DownscaleFilter::Bicubic;
	uint32_t bitrateKbps = 3000;
	std::vector<std::string> reasons; // plain sentences for the person
};

int tierFor(const PcFacts &facts);

// Hardware first, in vendor order: the GPU vendor's own family (NVIDIA nvenc, AMD amf, Intel qsv), then the other
// hardware families in the order nvenc, amf, qsv, then x264. Within a family: tier 4 prefers av1 > hevc > h264 and
// takes the first family (in that order) that has an AV1 or HEVC encoder, since that is what makes it tier 4; tiers
// 2 and 3 prefer h264 (what streaming services take) > hevc > av1.
Encoder chooseEncoder(const PcFacts &facts, int tier);

Recommendation recommend(const PcFacts &facts);

} // namespace cf::guard
