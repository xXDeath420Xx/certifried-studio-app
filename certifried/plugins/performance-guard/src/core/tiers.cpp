#include "tiers.hpp"

#include <array>
#include <cstdio>

namespace cf::guard {
namespace {

bool hasHardware(const PcFacts &f)
{
	for (Encoder e : f.encoders)
		if (isHardware(e))
			return true;
	return false;
}

bool hasHardwareAv1OrHevc(const PcFacts &f)
{
	for (Encoder e : f.encoders) {
		const EncoderInfo &i = encoderInfo(e);
		if (i.family != EncoderFamily::Software && (i.codec == Codec::Av1 || i.codec == Codec::Hevc))
			return true;
	}
	return false;
}

EncoderFamily ownFamily(GpuVendor v)
{
	switch (v) {
	case GpuVendor::Nvidia:
		return EncoderFamily::Nvenc;
	case GpuVendor::Amd:
		return EncoderFamily::Amf;
	case GpuVendor::Intel:
		return EncoderFamily::Qsv;
	case GpuVendor::Other:
		break;
	}
	return EncoderFamily::Software; // no own family
}

// Families in vendor order: the GPU's own first, then the rest in nvenc, amf, qsv order.
std::array<EncoderFamily, 3> familyOrder(GpuVendor v)
{
	std::array<EncoderFamily, 3> out{};
	size_t n = 0;
	const EncoderFamily own = ownFamily(v);
	if (own != EncoderFamily::Software)
		out[n++] = own;
	for (EncoderFamily f : {EncoderFamily::Nvenc, EncoderFamily::Amf, EncoderFamily::Qsv})
		if (f != own)
			out[n++] = f;
	return out;
}

bool pick(const PcFacts &f, EncoderFamily family, const std::array<Codec, 3> &prefer, bool onlyAv1Hevc,
	  Encoder &out)
{
	for (Codec c : prefer) {
		if (onlyAv1Hevc && c == Codec::H264)
			continue;
		for (Encoder e : f.encoders) {
			const EncoderInfo &i = encoderInfo(e);
			if (i.family == family && i.codec == c) {
				out = e;
				return true;
			}
		}
	}
	return false;
}

// A driver's GPU name goes into a sentence the person reads: keep printable ASCII only and bound it.
std::string cleanName(const std::string &name)
{
	std::string out;
	for (unsigned char ch : name) {
		if (out.size() >= 64)
			break;
		out.push_back(ch >= 0x20 && ch < 0x7f ? static_cast<char>(ch) : '?');
	}
	return out;
}

const char *codecWord(Codec c)
{
	switch (c) {
	case Codec::H264:
		return "H.264";
	case Codec::Hevc:
		return "HEVC";
	case Codec::Av1:
		return "AV1";
	}
	return "H.264";
}

const char *familyWord(EncoderFamily f)
{
	switch (f) {
	case EncoderFamily::Nvenc:
		return "NVIDIA NVENC";
	case EncoderFamily::Amf:
		return "AMD AMF";
	case EncoderFamily::Qsv:
		return "Intel Quick Sync";
	case EncoderFamily::Software:
		break;
	}
	return "the x264 software encoder";
}

} // namespace

int tierFor(const PcFacts &f)
{
	if (f.vramMB >= kTier4VramMB && hasHardwareAv1OrHevc(f))
		return 4;
	if (f.vramMB >= kTier3VramMB && hasHardware(f))
		return 3;
	if (hasHardware(f))
		return 2;
	return 1;
}

Encoder chooseEncoder(const PcFacts &f, int tier)
{
	if (tier <= 1)
		return Encoder::X264;
	const std::array<Codec, 3> modern{Codec::Av1, Codec::Hevc, Codec::H264};
	const std::array<Codec, 3> compatible{Codec::H264, Codec::Hevc, Codec::Av1};
	const auto &prefer = tier >= 4 ? modern : compatible;
	const auto families = familyOrder(f.gpuVendor);
	Encoder e = Encoder::X264;
	if (tier >= 4) {
		for (EncoderFamily fam : families)
			if (pick(f, fam, prefer, true, e))
				return e;
	}
	for (EncoderFamily fam : families)
		if (pick(f, fam, prefer, false, e))
			return e;
	return Encoder::X264;
}

Recommendation recommend(const PcFacts &f)
{
	Recommendation r;
	r.tier = tierFor(f);
	r.encoder = chooseEncoder(f, r.tier);

	switch (r.tier) {
	case 4:
	case 3:
		r.canvasWidth = r.outputWidth = 1920;
		r.canvasHeight = r.outputHeight = 1080;
		r.fps = 60;
		r.bitrateKbps = 6000;
		break;
	case 2:
		r.canvasWidth = r.outputWidth = 1920;
		r.canvasHeight = r.outputHeight = 1080;
		r.fps = 30;
		r.bitrateKbps = 4500;
		break;
	default:
		r.canvasWidth = r.outputWidth = 1280;
		r.canvasHeight = r.outputHeight = 720;
		r.fps = 30;
		r.bitrateKbps = 3000;
		break;
	}
	r.downscaleFilter = r.tier >= 3 ? DownscaleFilter::Lanczos : DownscaleFilter::Bicubic;

	char line[256];
	const std::string gpu = cleanName(f.gpuName);
	if (f.vramMB > 0) {
		std::snprintf(line, sizeof line, "Your graphics card%s%s%s has about %.1f GB of video memory.",
			      gpu.empty() ? "" : " (", gpu.c_str(), gpu.empty() ? "" : ")", f.vramMB / 1000.0);
	} else {
		std::snprintf(line, sizeof line, "The amount of video memory on your graphics card could not be read.");
	}
	r.reasons.push_back(line);

	switch (r.tier) {
	case 4:
		r.reasons.push_back("It has 10 GB or more of video memory and a hardware AV1 or HEVC encoder, so it gets the top quality tier.");
		break;
	case 3:
		r.reasons.push_back("It has 6 GB or more of video memory and a hardware encoder, so it gets a high quality tier.");
		break;
	case 2:
		r.reasons.push_back("It has a hardware encoder but less than 6 GB of video memory, so it gets a balanced quality tier.");
		break;
	default:
		r.reasons.push_back("No hardware encoder was found, so the recommendation is a light setup the CPU can keep up with.");
		break;
	}

	const EncoderInfo &chosen = encoderInfo(r.encoder);
	if (r.tier <= 1) {
		r.reasons.push_back("The encoder is x264, which runs on the CPU.");
	} else {
		std::snprintf(line, sizeof line, "The encoder is %s (%s), which runs on the graphics card and spares the CPU.",
			      familyWord(chosen.family), codecWord(chosen.codec));
		r.reasons.push_back(line);
	}

	std::snprintf(line, sizeof line, "Recommended stream: %ux%u at %u frames per second, %u kbps, scaled with %s.",
		      r.outputWidth, r.outputHeight, r.fps, r.bitrateKbps, filterId(r.downscaleFilter));
	r.reasons.push_back(line);
	return r;
}

} // namespace cf::guard
