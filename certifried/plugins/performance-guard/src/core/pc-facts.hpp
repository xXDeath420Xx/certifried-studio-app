#pragma once

// What the performance guard knows about this PC (Task 3.1). Pure data and name tables: no OBS, no Qt, no Windows
// headers. Task 3.2's probes fill a PcFacts; recommend() (tiers.hpp) reads it.

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace cf::guard {

enum class GpuVendor { Nvidia, Amd, Intel, Other };

enum class Encoder {
	NvencH264,
	NvencHevc,
	NvencAv1,
	AmfH264,
	AmfHevc,
	AmfAv1,
	QsvH264,
	QsvHevc,
	QsvAv1,
	X264,
};

enum class Codec { H264, Hevc, Av1 };

// Hardware families, in the fixed order used after the GPU's own vendor.
enum class EncoderFamily { Nvenc, Amf, Qsv, Software };

struct EncoderInfo {
	Encoder encoder;
	const char *id; // stable wire/ini name, the brief's spelling
	EncoderFamily family;
	Codec codec;
};

inline constexpr EncoderInfo kEncoderTable[] = {
	{Encoder::NvencH264, "nvenc_h264", EncoderFamily::Nvenc, Codec::H264},
	{Encoder::NvencHevc, "nvenc_hevc", EncoderFamily::Nvenc, Codec::Hevc},
	{Encoder::NvencAv1, "nvenc_av1", EncoderFamily::Nvenc, Codec::Av1},
	{Encoder::AmfH264, "amf_h264", EncoderFamily::Amf, Codec::H264},
	{Encoder::AmfHevc, "amf_hevc", EncoderFamily::Amf, Codec::Hevc},
	{Encoder::AmfAv1, "amf_av1", EncoderFamily::Amf, Codec::Av1},
	{Encoder::QsvH264, "qsv_h264", EncoderFamily::Qsv, Codec::H264},
	{Encoder::QsvHevc, "qsv_hevc", EncoderFamily::Qsv, Codec::Hevc},
	{Encoder::QsvAv1, "qsv_av1", EncoderFamily::Qsv, Codec::Av1},
	{Encoder::X264, "x264", EncoderFamily::Software, Codec::H264},
};

inline const EncoderInfo &encoderInfo(Encoder e)
{
	for (const EncoderInfo &info : kEncoderTable)
		if (info.encoder == e)
			return info;
	return kEncoderTable[9]; // unreachable for valid enum values; x264 is the safe answer
}

inline const char *encoderId(Encoder e)
{
	return encoderInfo(e).id;
}

inline bool isHardware(Encoder e)
{
	return encoderInfo(e).family != EncoderFamily::Software;
}

// Exact match on the stable id; anything else (including untrusted text from a probe) is nullopt.
inline std::optional<Encoder> encoderFromId(std::string_view id)
{
	for (const EncoderInfo &info : kEncoderTable)
		if (id == info.id)
			return info.encoder;
	return std::nullopt;
}

inline const char *vendorId(GpuVendor v)
{
	switch (v) {
	case GpuVendor::Nvidia:
		return "nvidia";
	case GpuVendor::Amd:
		return "amd";
	case GpuVendor::Intel:
		return "intel";
	case GpuVendor::Other:
		break;
	}
	return "other";
}

inline GpuVendor vendorFromId(std::string_view id)
{
	if (id == "nvidia")
		return GpuVendor::Nvidia;
	if (id == "amd")
		return GpuVendor::Amd;
	if (id == "intel")
		return GpuVendor::Intel;
	return GpuVendor::Other;
}

struct PcFacts {
	GpuVendor gpuVendor = GpuVendor::Other;
	std::string gpuName;
	uint32_t vramMB = 0;
	uint32_t cpuCores = 0;
	uint32_t cpuThreads = 0;
	uint32_t ramMB = 0;
	std::set<Encoder> encoders;
};

} // namespace cf::guard
