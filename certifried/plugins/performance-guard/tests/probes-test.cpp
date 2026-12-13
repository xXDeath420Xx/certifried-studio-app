// Probe rules (Task 3.2): GPU vendor ids, OBS encoder ids, NVML-to-DXGI matching, PDH GPU Engine instances and the
// per-adapter utilisation, stats deltas, and the facts log line.

#include <cmath>
#include <limits>
#include <string>

#include "check.hpp"
#include "probe-rules.hpp"

using namespace cf::guard;

static bool contains(const std::string &s, const char *part)
{
	return s.find(part) != std::string::npos;
}

static void vendors()
{
	CHECK(vendorFromPciId(0x10DE) == GpuVendor::Nvidia);
	CHECK(vendorFromPciId(0x1002) == GpuVendor::Amd);
	CHECK(vendorFromPciId(0x1022) == GpuVendor::Amd);
	CHECK(vendorFromPciId(0x8086) == GpuVendor::Intel);
	CHECK(vendorFromPciId(0x1414) == GpuVendor::Other); // WARP (the CI runner)
	CHECK(vendorFromPciId(0) == GpuVendor::Other);
	CHECK(vendorFromPciId(0xFFFFFFFF) == GpuVendor::Other);
}

static void encoders()
{
	// OBS 33.0.3's registered ids (plugins/obs-nvenc, obs-ffmpeg/texture-amf.cpp, obs-qsv11, obs-x264).
	CHECK(classifyEncoder("obs_nvenc_h264_tex", "h264") == Encoder::NvencH264);
	CHECK(classifyEncoder("obs_nvenc_hevc_tex", "hevc") == Encoder::NvencHevc);
	CHECK(classifyEncoder("obs_nvenc_av1_tex", "av1") == Encoder::NvencAv1);
	CHECK(classifyEncoder("obs_nvenc_h264_soft", "h264") == Encoder::NvencH264);
	CHECK(classifyEncoder("h264_texture_amf", "h264") == Encoder::AmfH264);
	CHECK(classifyEncoder("h265_texture_amf", "hevc") == Encoder::AmfHevc);
	CHECK(classifyEncoder("av1_texture_amf", "av1") == Encoder::AmfAv1);
	CHECK(classifyEncoder("obs_qsv11_v2", "h264") == Encoder::QsvH264);
	CHECK(classifyEncoder("obs_qsv11_hevc", "hevc") == Encoder::QsvHevc);
	CHECK(classifyEncoder("obs_qsv11_av1", "av1") == Encoder::QsvAv1);
	CHECK(classifyEncoder("obs_x264", "h264") == Encoder::X264);

	CHECK(!classifyEncoder("obs_x264", "hevc"));      // x264 is H.264 only
	CHECK(!classifyEncoder("ffmpeg_svt_av1", "av1")); // software AV1
	CHECK(!classifyEncoder("ffmpeg_aom_av1", "av1"));
	CHECK(!classifyEncoder("ffmpeg_vaapi", "h264"));
	CHECK(!classifyEncoder("obs_nvenc_h264_tex", "prores")); // unknown codec
	CHECK(!classifyEncoder("obs_nvenc_h264_tex", ""));
	CHECK(!classifyEncoder("", "h264"));
	CHECK(!classifyEncoder("nvencamf", "h264"));                      // two families in one id: no guess
	CHECK(!classifyEncoder("OBS_NVENC_H264_TEX", "H264"));            // exact spelling only
	CHECK(!classifyEncoder(std::string(300, 'n') + "nvenc", "h264")); // overlong id
}

static void nvmlMatch()
{
	// RTX 4080: vendor 0x10DE, device 0x2704, subsystem 0x167A1462.
	CHECK(nvmlMatchesAdapter((0x2704u << 16) | 0x10DEu, 0x167A1462u, 0x10DE, 0x2704, 0x167A1462u));
	CHECK(!nvmlMatchesAdapter((0x2704u << 16) | 0x10DEu, 0x167A1462u, 0x10DE, 0x2705, 0x167A1462u));
	CHECK(!nvmlMatchesAdapter((0x2704u << 16) | 0x10DEu, 0x167A1462u, 0x10DE, 0x2704, 0x11111111u));
	CHECK(!nvmlMatchesAdapter((0x2704u << 16) | 0x10DEu, 0x167A1462u, 0x1002, 0x2704, 0x167A1462u));
	// DXGI sometimes reports subsystem 0 (virtual adapters): then vendor and device decide.
	CHECK(nvmlMatchesAdapter((0x2704u << 16) | 0x10DEu, 0x167A1462u, 0x10DE, 0x2704, 0));
}

static void pdhInstances()
{
	const auto i = parseGpuEngineInstance(L"pid_1234_luid_0x00000000_0x0000C0A3_phys_0_eng_3_engtype_VideoEncode");
	CHECK(i && i->pid == 1234 && i->luid.high == 0 && i->luid.low == 0xC0A3 && i->phys == 0 && i->eng == 3 &&
	      i->engType == "VideoEncode");
	const auto j = parseGpuEngineInstance(L"pid_0_luid_0xFFFFFFFF_0x80000001_phys_1_eng_12_engtype_3D");
	CHECK(j && j->luid.high == -1 && j->luid.low == 0x80000001u && j->phys == 1 && j->eng == 12 &&
	      j->engType == "3D");
	// Engine types with spaces and an empty type are both real.
	const auto k = parseGpuEngineInstance(L"pid_8_luid_0x00000000_0x00011D2C_phys_0_eng_5_engtype_Video Decode");
	CHECK(k && k->engType == "Video Decode");
	CHECK(parseGpuEngineInstance(L"pid_8_luid_0x00000000_0x00011D2C_phys_0_eng_5_engtype_"));

	CHECK(!parseGpuEngineInstance(L""));
	CHECK(!parseGpuEngineInstance(L"_Total"));
	CHECK(!parseGpuEngineInstance(L"pid_x_luid_0x0_0x0_phys_0_eng_0_engtype_3D"));
	CHECK(!parseGpuEngineInstance(L"pid_1_luid_00000000_0x0000C0A3_phys_0_eng_3_engtype_3D"));    // no 0x
	CHECK(!parseGpuEngineInstance(L"pid_1_luid_0x1FFFFFFFF_0x0000C0A3_phys_0_eng_3_engtype_3D")); // 33 bits
	CHECK(!parseGpuEngineInstance(L"pid_1_luid_0x00000000_0x0000C0A3_phys_0_eng_99999999999_engtype_3D"));
	CHECK(!parseGpuEngineInstance(L"pid_1_luid_0x00000000_0x0000C0A3_phys_0_eng_3"));
	CHECK(!parseGpuEngineInstance(std::wstring(L"pid_1_luid_0x00000000_0x0000C0A3_phys_0_eng_3_engtype_") +
				      std::wstring(500, L'x')));                                          // overlong
	CHECK(!parseGpuEngineInstance(L"pid_1_luid_0x00000000_0x0000C0A3_phys_0_eng_3_engtype_3\x00e9")); // non-ASCII
}

static void utilization()
{
	const AdapterLuid gpu{0, 0xC0A3};
	const AdapterLuid other{0, 0xD1};
	std::vector<std::pair<std::wstring, double>> v = {
		// 3D engine 0: two processes, 30 + 25 = 55.
		{L"pid_10_luid_0x00000000_0x0000C0A3_phys_0_eng_0_engtype_3D", 30.0},
		{L"pid_11_luid_0x00000000_0x0000C0A3_phys_0_eng_0_engtype_3D", 25.0},
		// Video encode engine 3: 40.
		{L"pid_10_luid_0x00000000_0x0000C0A3_phys_0_eng_3_engtype_VideoEncode", 40.0},
		// Another adapter (iGPU) at 90 must not count.
		{L"pid_12_luid_0x00000000_0x000000D1_phys_0_eng_0_engtype_3D", 90.0},
		// Junk is skipped.
		{L"_Total", 99.0},
		{L"pid_13_luid_0x00000000_0x0000C0A3_phys_0_eng_1_engtype_Copy",
		 std::numeric_limits<double>::quiet_NaN()},
		{L"pid_14_luid_0x00000000_0x0000C0A3_phys_0_eng_1_engtype_Copy", -5.0},
	};
	const auto u = gpuUtilization(v, gpu);
	CHECK(u && std::fabs(*u - 55.0) < 1e-9); // busiest engine (3D) summed over processes
	const auto o = gpuUtilization(v, other);
	CHECK(o && std::fabs(*o - 90.0) < 1e-9);
	CHECK(!gpuUtilization(v, AdapterLuid{1, 0xC0A3})); // high part differs: not this adapter
	CHECK(!gpuUtilization({}, gpu));

	// Capped at 100 when per-process rounding adds up past it.
	v.push_back({L"pid_15_luid_0x00000000_0x0000C0A3_phys_0_eng_0_engtype_3D", 60.0});
	const auto capped = gpuUtilization(v, gpu);
	CHECK(capped && *capped == 100.0);

	// An adapter with instances that are all idle reads 0, not "unknown".
	const auto idle = gpuUtilization({{L"pid_1_luid_0x00000000_0x0000C0A3_phys_0_eng_0_engtype_3D", 0.0}}, gpu);
	CHECK(idle && *idle == 0.0);
}

static void deltas()
{
	StatsSample a;
	a.renderLagged = 10;
	a.renderTotal = 1000;
	a.encodeSkipped = 2;
	a.encodeTotal = 900;
	a.netDropped = 5;
	a.netTotal = 800;
	a.avgFrameTimeNs = 4000000;
	a.frameIntervalNs = 16666667;
	a.gpuUtil = 50.0;
	a.gpuTempC = 61.0;
	a.vramUsedMB = 900.0;
	a.vramBudgetMB = 12000.0;
	a.browserSourcesActive = 3;

	// No previous reading: no deltas yet, gauges as read.
	const Sample first = toSample(nullptr, a);
	CHECK(first.renderLagged == 0 && first.renderTotal == 0 && first.encodeTotal == 0 && first.netTotal == 0);
	CHECK(first.gpuUtil == 50.0 && first.gpuTempC == 61.0 && first.vramUsedMB == 900.0 &&
	      first.vramBudgetMB == 12000.0 && first.browserSourcesActive == 3 && first.avgFrameTimeNs == 4000000 &&
	      first.frameIntervalNs == 16666667);

	StatsSample b = a;
	b.renderLagged = 13;
	b.renderTotal = 1060;
	b.encodeSkipped = 2;
	b.encodeTotal = 960;
	b.netDropped = 9;
	b.netTotal = 860;
	b.gpuUtil.reset();
	b.gpuTempC.reset();
	b.vramUsedMB.reset();
	b.vramBudgetMB.reset();
	const Sample s = toSample(&a, b);
	CHECK(s.renderLagged == 3 && s.renderTotal == 60 && s.encodeSkipped == 0 && s.encodeTotal == 60 &&
	      s.netDropped == 4 && s.netTotal == 60);
	CHECK(!s.gpuUtil && !s.gpuTempC && s.vramUsedMB == 0.0 && s.vramBudgetMB == 0.0); // unknown stays unknown

	// The stream restarted: its counters went back down, so they count from zero again.
	StatsSample c = b;
	c.netDropped = 1;
	c.netTotal = 55;
	const Sample r = toSample(&b, c);
	CHECK(r.netDropped == 1 && r.netTotal == 55 && r.renderTotal == 0);

	// The stream stopped: no service output, counters read 0, delta 0 (never a huge negative wrap).
	StatsSample d = b;
	d.netDropped = 0;
	d.netTotal = 0;
	const Sample stopped = toSample(&b, d);
	CHECK(stopped.netDropped == 0 && stopped.netTotal == 0);
}

static void factsLine()
{
	PcFacts f;
	f.gpuVendor = GpuVendor::Nvidia;
	f.gpuName = "NVIDIA GeForce RTX 5080";
	f.vramMB = 16303;
	f.cpuCores = 16;
	f.cpuThreads = 32;
	f.ramMB = 65291;
	f.encoders = {Encoder::X264, Encoder::NvencAv1, Encoder::NvencH264, Encoder::NvencHevc};
	FactsLogExtra x;
	x.encodersTested = 3;
	x.probeMs = 12;
	x.adapterSource = "device";
	const std::string line = formatFactsLine(f, x);
	CHECK(line ==
	      "[performance-guard] facts gpu=\"NVIDIA GeForce RTX 5080\" vendor=nvidia vramMB=16303 cpuCores=16 "
	      "cpuThreads=32 ramMB=65291 encoders=nvenc_h264,nvenc_hevc,nvenc_av1,x264 tested=3/3 "
	      "adapter=device probe_ms=12");

	// WARP on the CI runner, an output active at the time, and a hostile name.
	PcFacts w;
	w.gpuName = "Microsoft Basic Render Driver\"\n[performance-guard] facts gpu=\"fake";
	w.encoders = {Encoder::X264};
	FactsLogExtra y;
	y.encoderTestSkipped = true;
	y.adapterSource = "index";
	const std::string wl = formatFactsLine(w, y);
	CHECK(contains(wl, "vendor=other"));
	CHECK(contains(wl, "tested=skipped"));
	CHECK(wl.find('\n') == std::string::npos);
	CHECK(wl.find("gpu=\"Microsoft Basic Render Driver'?[performance-guard] facts gpu='fake\"") !=
	      std::string::npos);

	// Failed test-creates are counted; nothing known gives an explicit empty name, not a missing field.
	FactsLogExtra z;
	z.encodersTested = 2;
	z.encodersTestFailed = 1;
	CHECK(contains(formatFactsLine(PcFacts{}, z), "gpu=\"\" vendor=other"));
	CHECK(contains(formatFactsLine(PcFacts{}, z), "encoders=none tested=1/2 adapter=none"));

	CHECK(cleanText("abc", 2) == "ab");
	CHECK(cleanText("a\tb\x7f\xc3\xa9", 10) == "a?b???");
	CHECK(cleanText("back\\slash", 20) == "back'slash");
}

int main()
{
	vendors();
	encoders();
	nvmlMatch();
	pdhInstances();
	utilization();
	deltas();
	factsLine();
	return CHECK_RESULT();
}
