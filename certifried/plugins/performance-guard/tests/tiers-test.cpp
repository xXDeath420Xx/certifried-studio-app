// Tier table and recommendation (Task 3.1): every tier boundary, encoder order, defaults, reasons.

#include <string>

#include "check.hpp"
#include "fix-rules.hpp"
#include "tiers.hpp"

using namespace cf::guard;

static PcFacts facts(GpuVendor v, uint32_t vramMB, std::set<Encoder> enc)
{
	PcFacts f;
	f.gpuVendor = v;
	f.gpuName = "Test GPU";
	f.vramMB = vramMB;
	f.cpuCores = 8;
	f.cpuThreads = 16;
	f.ramMB = 32768;
	f.encoders = std::move(enc);
	f.encoders.insert(Encoder::X264);
	return f;
}

static void tierBoundaries()
{
	// Tier 1: x264 only, whatever the VRAM.
	CHECK(tierFor(facts(GpuVendor::Other, 24000, {})) == 1);
	CHECK(tierFor(PcFacts{}) == 1); // nothing known at all

	// Tier 2: a hardware encoder, VRAM under 6 GB.
	CHECK(tierFor(facts(GpuVendor::Intel, 4096, {Encoder::QsvH264})) == 2);
	CHECK(tierFor(facts(GpuVendor::Nvidia, 5999, {Encoder::NvencH264})) == 2);
	CHECK(tierFor(facts(GpuVendor::Nvidia, 0, {Encoder::NvencH264})) == 2); // VRAM unknown: stays tier 2

	// Tier 3: 6 GB and any hardware encoder.
	CHECK(tierFor(facts(GpuVendor::Nvidia, 6000, {Encoder::NvencH264})) == 3);
	CHECK(tierFor(facts(GpuVendor::Nvidia, 6144, {Encoder::NvencH264})) == 3);
	CHECK(tierFor(facts(GpuVendor::Amd, 8192, {Encoder::AmfH264})) == 3);
	// Plenty of VRAM but only H.264 hardware: tier 3, not 4.
	CHECK(tierFor(facts(GpuVendor::Nvidia, 12288, {Encoder::NvencH264})) == 3);
	CHECK(tierFor(facts(GpuVendor::Nvidia, 9999, {Encoder::NvencAv1})) == 3);

	// Tier 4: 10 GB and hardware AV1 or HEVC.
	CHECK(tierFor(facts(GpuVendor::Nvidia, 10000, {Encoder::NvencHevc})) == 4);
	CHECK(tierFor(facts(GpuVendor::Nvidia, 10240, {Encoder::NvencH264, Encoder::NvencAv1})) == 4);
	CHECK(tierFor(facts(GpuVendor::Amd, 16384, {Encoder::AmfH264, Encoder::AmfHevc})) == 4);
	CHECK(tierFor(facts(GpuVendor::Intel, 12000, {Encoder::QsvAv1})) == 4);
}

static void defaults()
{
	const Recommendation t4 = recommend(facts(GpuVendor::Nvidia, 16384, {Encoder::NvencH264, Encoder::NvencAv1}));
	CHECK(t4.tier == 4);
	CHECK(t4.outputWidth == 1920 && t4.outputHeight == 1080 && t4.canvasWidth == 1920 && t4.canvasHeight == 1080);
	CHECK(t4.fps == 60 && t4.bitrateKbps == 6000);
	CHECK(t4.downscaleFilter == DownscaleFilter::Lanczos);

	const Recommendation t3 = recommend(facts(GpuVendor::Nvidia, 6144, {Encoder::NvencH264}));
	CHECK(t3.tier == 3);
	CHECK(t3.outputWidth == 1920 && t3.outputHeight == 1080 && t3.fps == 60 && t3.bitrateKbps == 6000);
	CHECK(t3.downscaleFilter == DownscaleFilter::Lanczos);
	CHECK(t3.encoder == Encoder::NvencH264);

	const Recommendation t2 = recommend(facts(GpuVendor::Intel, 4096, {Encoder::QsvH264}));
	CHECK(t2.tier == 2);
	CHECK(t2.outputWidth == 1920 && t2.outputHeight == 1080 && t2.fps == 30 && t2.bitrateKbps == 4500);
	CHECK(t2.downscaleFilter == DownscaleFilter::Bicubic);
	CHECK(t2.encoder == Encoder::QsvH264);

	const Recommendation t1 = recommend(facts(GpuVendor::Other, 2048, {}));
	CHECK(t1.tier == 1);
	CHECK(t1.outputWidth == 1280 && t1.outputHeight == 720 && t1.canvasWidth == 1280 && t1.fps == 30 &&
	      t1.bitrateKbps == 3000);
	CHECK(t1.downscaleFilter == DownscaleFilter::Bicubic);
	CHECK(t1.encoder == Encoder::X264);
}

static void encoderOrder()
{
	// The GPU vendor's own family wins over another hardware family.
	CHECK(recommend(facts(GpuVendor::Nvidia, 8192, {Encoder::QsvH264, Encoder::NvencH264})).encoder ==
	      Encoder::NvencH264);
	CHECK(recommend(facts(GpuVendor::Amd, 8192, {Encoder::QsvH264, Encoder::NvencH264, Encoder::AmfH264})).encoder ==
	      Encoder::AmfH264);
	CHECK(recommend(facts(GpuVendor::Intel, 8192, {Encoder::NvencH264, Encoder::QsvH264})).encoder ==
	      Encoder::QsvH264);
	// No own family: another hardware family before x264 (Other GPU, iGPU Quick Sync present).
	CHECK(recommend(facts(GpuVendor::Other, 2048, {Encoder::QsvH264})).encoder == Encoder::QsvH264);
	// Vendor says NVIDIA but no NVENC (old card): next family in order, amf before qsv.
	CHECK(recommend(facts(GpuVendor::Nvidia, 2048, {Encoder::QsvH264, Encoder::AmfH264})).encoder ==
	      Encoder::AmfH264);
	// The stream encoder is H.264 at every tier (R34): tier 4 must not pick AV1/HEVC.
	CHECK(recommend(facts(GpuVendor::Nvidia, 8192, {Encoder::NvencAv1, Encoder::NvencHevc, Encoder::NvencH264})).encoder ==
	      Encoder::NvencH264);
	{
		const Recommendation r = recommend(
			facts(GpuVendor::Nvidia, 12288, {Encoder::NvencAv1, Encoder::NvencHevc, Encoder::NvencH264}));
		CHECK(r.tier == 4 && r.encoder == Encoder::NvencH264);
		bool says = false;
		for (const std::string &s : r.reasons)
			says = says || s.find("H.264 is used for streaming") != std::string::npos;
		CHECK(says);
	}
	CHECK(recommend(facts(GpuVendor::Amd, 16384, {Encoder::AmfAv1, Encoder::AmfHevc, Encoder::AmfH264})).encoder ==
	      Encoder::AmfH264);
	CHECK(recommend(facts(GpuVendor::Intel, 12000, {Encoder::QsvAv1, Encoder::QsvH264})).encoder == Encoder::QsvH264);
	// A family without _h264 is skipped: next family that has one, then x264.
	CHECK(recommend(facts(GpuVendor::Nvidia, 8192, {Encoder::NvencAv1, Encoder::QsvH264})).encoder == Encoder::QsvH264);
	CHECK(recommend(facts(GpuVendor::Nvidia, 12288, {Encoder::NvencAv1, Encoder::NvencHevc})).encoder == Encoder::X264);
	// Tier 4 through the iGPU's AV1 while the dGPU has H.264: the dGPU's H.264, vendor order.
	CHECK(recommend(facts(GpuVendor::Nvidia, 12288, {Encoder::NvencH264, Encoder::QsvAv1})).encoder ==
	      Encoder::NvencH264);
	// x264 is never picked while hardware exists.
	for (const EncoderInfo &info : kEncoderTable) {
		if (info.family == EncoderFamily::Software || info.codec != Codec::H264)
			continue;
		CHECK(isHardware(recommend(facts(GpuVendor::Other, 0, {info.encoder})).encoder));
	}
}

static void reasons()
{
	for (int i = 0; i < 4; ++i) {
		PcFacts f;
		if (i == 0)
			f = facts(GpuVendor::Other, 1024, {});
		else if (i == 1)
			f = facts(GpuVendor::Intel, 4096, {Encoder::QsvH264});
		else if (i == 2)
			f = facts(GpuVendor::Amd, 8192, {Encoder::AmfH264});
		else
			f = facts(GpuVendor::Nvidia, 16384, {Encoder::NvencAv1});
		const Recommendation r = recommend(f);
		CHECK(r.tier == i + 1);
		CHECK(r.reasons.size() >= 3);
		for (const std::string &s : r.reasons) {
			CHECK(!s.empty());
			CHECK(s.back() == '.'); // a plain sentence
			CHECK(s.size() < 255);
		}
	}
	// A hostile GPU name cannot inject control characters or grow the sentence without bound.
	PcFacts f = facts(GpuVendor::Nvidia, 8192, {Encoder::NvencH264});
	f.gpuName = std::string("Evil\n\x1b[31m") + std::string(5000, 'A');
	const Recommendation r = recommend(f);
	for (const std::string &s : r.reasons) {
		CHECK(s.size() < 255);
		for (unsigned char ch : s)
			CHECK(ch >= 0x20 && ch < 0x7f);
	}
}

static void names()
{
	CHECK(std::string(encoderId(Encoder::NvencAv1)) == "nvenc_av1");
	CHECK(std::string(encoderId(Encoder::X264)) == "x264");
	for (const EncoderInfo &info : kEncoderTable) {
		const auto back = encoderFromId(info.id);
		CHECK(back && *back == info.encoder);
	}
	CHECK(!encoderFromId("nvenc_h265"));
	CHECK(!encoderFromId(""));
	CHECK(vendorFromId("nvidia") == GpuVendor::Nvidia && vendorFromId("AMD") == GpuVendor::Other);
	CHECK(std::string(vendorId(GpuVendor::Intel)) == "intel");
}

// Task 4.1: performance_guard_recommend's JSON, which the bridge's first-run wizard reads (certifried-bridge
// src/firstrun/firstrun-rules.cpp parseRecommendation: these exact keys, sizes as [w, h]).
static void recommendationJsonShape()
{
	CHECK(recommendationJson(std::nullopt) == "{\"recommendation\":null}");
	Recommendation r;
	r.tier = 3;
	r.encoder = Encoder::NvencH264;
	r.canvasWidth = 1920;
	r.canvasHeight = 1080;
	r.outputWidth = 1280;
	r.outputHeight = 720;
	r.fps = 60;
	r.downscaleFilter = DownscaleFilter::Lanczos;
	r.bitrateKbps = 6000;
	r.reasons = {"One \"quoted\".", "Two."};
	CHECK(recommendationJson(r) ==
	      "{\"tier\":3,\"encoder\":\"nvenc_h264\",\"canvas\":[1920,1080],\"output\":[1280,720],\"fps\":60,"
	      "\"downscaleFilter\":\"lanczos\",\"bitrateKbps\":6000,\"reasons\":[\"One \\\"quoted\\\".\",\"Two.\"]}");
	// A real recommendation round-trips through the same shape.
	const std::string j = recommendationJson(recommend(facts(GpuVendor::Other, 0, {})));
	CHECK(j.rfind("{\"tier\":1,\"encoder\":\"x264\",\"canvas\":[1280,720],\"output\":[1280,720],\"fps\":30,", 0) == 0);
}

int main()
{
	tierBoundaries();
	defaults();
	encoderOrder();
	reasons();
	names();
	recommendationJsonShape();
	return CHECK_RESULT();
}
