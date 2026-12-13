#include "probe-rules.hpp"

#include <algorithm>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

namespace cf::guard {
namespace {

std::string fmt(const char *format, ...)
{
	char buf[512];
	va_list args;
	va_start(args, format);
	const int n = std::vsnprintf(buf, sizeof(buf), format, args);
	va_end(args);
	if (n < 0) {
		return {};
	}
	return std::string(buf, std::min<size_t>(static_cast<size_t>(n), sizeof(buf) - 1));
}

WinCheck makeCheck(const char *id, bool ok, std::string text)
{
	WinCheck c;
	c.id = id;
	c.ok = ok;
	c.text = std::move(text);
	c.settingsUri = settingsUriFor(id);
	return c;
}

bool isDigit(wchar_t c)
{
	return c >= L'0' && c <= L'9';
}

int hexValue(wchar_t c)
{
	if (c >= L'0' && c <= L'9') {
		return c - L'0';
	}
	if (c >= L'a' && c <= L'f') {
		return c - L'a' + 10;
	}
	if (c >= L'A' && c <= L'F') {
		return c - L'A' + 10;
	}
	return -1;
}

// Parsers for parseGpuEngineInstance: each consumes from s at pos and advances it; false on any mismatch.
bool expect(std::wstring_view s, size_t &pos, std::wstring_view lit)
{
	if (s.substr(pos, lit.size()) != lit) {
		return false;
	}
	pos += lit.size();
	return true;
}

bool decimal(std::wstring_view s, size_t &pos, uint32_t &out)
{
	uint64_t v = 0;
	size_t n = 0;
	while (pos < s.size() && isDigit(s[pos])) {
		if (++n > 10) {
			return false;
		}
		v = v * 10 + static_cast<uint64_t>(s[pos] - L'0');
		++pos;
	}
	if (n == 0 || v > UINT32_MAX) {
		return false;
	}
	out = static_cast<uint32_t>(v);
	return true;
}

bool hex32(std::wstring_view s, size_t &pos, uint32_t &out)
{
	if (!expect(s, pos, L"0x")) {
		return false;
	}
	uint32_t v = 0;
	size_t n = 0;
	while (pos < s.size() && hexValue(s[pos]) >= 0) {
		if (++n > 8) {
			return false;
		}
		v = (v << 4) | static_cast<uint32_t>(hexValue(s[pos]));
		++pos;
	}
	if (n == 0) {
		return false;
	}
	out = v;
	return true;
}

uint64_t counterDelta(uint64_t prev, uint64_t cur)
{
	return cur >= prev ? cur - prev : cur; // went down: the counter started again
}

bool isDriveLetter(wchar_t c)
{
	return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

wchar_t upper(wchar_t c)
{
	return (c >= L'a' && c <= L'z') ? static_cast<wchar_t>(c - L'a' + L'A') : c;
}

} // namespace

// ---- Windows checks --------------------------------------------------------------------------------------------------

const char *settingsUriFor(std::string_view checkId)
{
	if (checkId == kCheckHags) {
		return "ms-settings:display-advancedgraphics";
	}
	if (checkId == kCheckGameMode) {
		return "ms-settings:gaming-gamemode";
	}
	if (checkId == kCheckGameDvr) {
		return "ms-settings:gaming-gamebar";
	}
	if (checkId == kCheckPowerPlan) {
		return "ms-settings:powersleep";
	}
	if (checkId == kCheckDisk) {
		return "ms-settings:storagesense";
	}
	return "";
}

WinCheck hagsCheck(std::optional<uint32_t> hwSchMode)
{
	if (hwSchMode == 2u) {
		return makeCheck(
			kCheckHags, false,
			"Hardware-accelerated GPU scheduling is on. Streaming apps built on OBS can show render "
			"lag with it on; turn it off if you see that (some games' frame generation needs it on).");
	}
	if (hwSchMode == 1u) {
		return makeCheck(kCheckHags, true, "Hardware-accelerated GPU scheduling is off.");
	}
	return makeCheck(kCheckHags, true,
			 "Hardware-accelerated GPU scheduling: not available (the setting could not be read).");
}

WinCheck gameModeCheck(std::optional<uint32_t> autoGameModeEnabled)
{
	if (!autoGameModeEnabled) {
		return makeCheck(kCheckGameMode, true, "Game Mode is on (the Windows default).");
	}
	if (*autoGameModeEnabled == 0) {
		return makeCheck(
			kCheckGameMode, false,
			"Game Mode is off. With it on, Windows keeps background work from interrupting the game "
			"and the stream.");
	}
	return makeCheck(kCheckGameMode, true, "Game Mode is on.");
}

WinCheck gameDvrCheck(std::optional<uint32_t> gameDvrEnabled, std::optional<uint32_t> historicalCaptureEnabled)
{
	std::string captures;
	if (gameDvrEnabled) {
		captures = *gameDvrEnabled == 0 ? " Game Bar captures are off." : " Game Bar captures are allowed.";
	}
	if (historicalCaptureEnabled == 1u) {
		return makeCheck(
			kCheckGameDvr, false,
			"Xbox Game Bar background recording is on. Recording the last minutes all the time uses "
			"GPU and encoder time while you stream." +
				captures);
	}
	return makeCheck(kCheckGameDvr, true, "Xbox Game Bar background recording is off." + captures);
}

std::optional<uint32_t> registryDword(uint32_t type, const void *data, size_t size)
{
	if (type != kRegDword || size != sizeof(uint32_t) || !data) {
		return std::nullopt;
	}
	uint32_t v = 0;
	std::memcpy(&v, data, sizeof(v));
	return v;
}

WinCheck powerPlanCheck(std::optional<std::string> guidLower, std::string_view friendlyName)
{
	if (!guidLower) {
		return makeCheck(kCheckPowerPlan, true,
				 "Power plan: not available (the active plan could not be read).");
	}
	const std::string &g = *guidLower;
	if (g == kPowerSaverGuid) {
		return makeCheck(
			kCheckPowerPlan, false,
			"The power plan is Power saver, which slows the CPU and GPU down. Choose Balanced or a "
			"performance plan.");
	}
	std::string name;
	if (g == kBalancedGuid) {
		name = "Balanced";
	} else if (g == kHighPerformanceGuid) {
		name = "High performance";
	} else if (g == kUltimateGuid) {
		name = "Ultimate performance";
	} else {
		name = cleanText(friendlyName, 64);
		if (name.empty()) {
			name = "a custom plan";
		}
	}
	return makeCheck(kCheckPowerPlan, true, "The power plan is " + name + ".");
}

std::optional<double> freePercent(uint64_t freeBytes, uint64_t totalBytes)
{
	if (totalBytes == 0 || freeBytes > totalBytes) {
		return std::nullopt;
	}
	return static_cast<double>(static_cast<long double>(freeBytes) * 100.0L / static_cast<long double>(totalBytes));
}

WinCheck diskCheck(std::optional<DiskSpace> space, std::string_view volumeLabel, std::string_view reason)
{
	// A path for the person to read: printable ASCII, backslashes kept (cleanText turns them into quotes).
	std::string label;
	for (char ch : volumeLabel.substr(0, 260)) {
		label.push_back(ch == '\\' ? '\\' : cleanText(std::string_view(&ch, 1), 1)[0]);
	}
	if (!space) {
		const std::string why = reason.empty() ? std::string("the drive could not be read")
						       : cleanText(reason, 200);
		const std::string where = label.empty() ? std::string("the recording drive") : label;
		return makeCheck(kCheckDisk, true, "Free space on " + where + ": not available (" + why + ").");
	}
	const bool ok = space->freeBytes >= kDiskMinFreeBytes;
	const double gb = static_cast<double>(space->freeBytes) / static_cast<double>(kGiB);
	const std::string where = label.empty() ? std::string("The recording drive") : label;
	std::string text = where + fmt(" has %.1f GB free", gb);
	if (const auto pct = freePercent(space->freeBytes, space->totalBytes)) {
		text += fmt(" (%.0f%%)", *pct);
	}
	text += ".";
	if (!ok) {
		text += " A recording stops when the drive is full; free some space or record to another drive.";
	}
	return makeCheck(kCheckDisk, ok, std::move(text));
}

std::string formatDriverVersion(uint64_t umd)
{
	return fmt("%u.%u.%u.%u", static_cast<unsigned>((umd >> 48) & 0xFFFF),
		   static_cast<unsigned>((umd >> 32) & 0xFFFF), static_cast<unsigned>((umd >> 16) & 0xFFFF),
		   static_cast<unsigned>(umd & 0xFFFF));
}

std::string nvidiaDriverVersion(uint64_t umd)
{
	const uint64_t c = (umd >> 16) & 0xFFFF;
	const uint64_t d = umd & 0xFFFF;
	const uint64_t n = (c * 10000 + d) % 100000;
	return fmt("%03u.%02u", static_cast<unsigned>(n / 100), static_cast<unsigned>(n % 100));
}

WinCheck driverCheck(std::optional<uint64_t> umdQuadPart, GpuVendor vendor)
{
	if (!umdQuadPart) {
		return makeCheck(kCheckDriver, true, "GPU driver version: not available.");
	}
	const std::string win = formatDriverVersion(*umdQuadPart);
	if (vendor == GpuVendor::Nvidia) {
		return makeCheck(kCheckDriver, true,
				 "The GPU driver is version " + nvidiaDriverVersion(*umdQuadPart) + " (" + win + ").");
	}
	return makeCheck(kCheckDriver, true, "The GPU driver is version " + win + ".");
}

std::wstring volumeRootOf(std::wstring_view in)
{
	constexpr size_t kMaxPath = 32767;
	if (in.empty() || in.size() > kMaxPath || in.find(L'\0') != std::wstring_view::npos) {
		return {};
	}
	std::wstring s(in);
	std::replace(s.begin(), s.end(), L'/', L'\\');

	if (s.rfind(L"\\\\?\\", 0) == 0) {
		std::wstring rest = s.substr(4);
		if (rest.size() >= 4 && upper(rest[0]) == L'U' && upper(rest[1]) == L'N' && upper(rest[2]) == L'C' &&
		    rest[3] == L'\\') {
			s = L"\\\\" + rest.substr(4);
		} else if (rest.size() >= 2 && isDriveLetter(rest[0]) && rest[1] == L':') {
			s = rest;
		} else {
			return {}; // \\?\GLOBALROOT, \\?\Volume{...} and other namespaces
		}
	} else if (s.rfind(L"\\\\.\\", 0) == 0) {
		return {}; // devices
	}

	if (s.size() >= 2 && isDriveLetter(s[0]) && s[1] == L':') {
		if (s.size() > 2 && s[2] != L'\\') {
			return {}; // drive-relative ("C:folder")
		}
		if (s.find(L':', 2) != std::wstring::npos) {
			return {}; // alternate data stream
		}
		return std::wstring(1, upper(s[0])) + L":\\";
	}

	if (s.rfind(L"\\\\", 0) == 0) {
		if (s.find(L':') != std::wstring::npos) {
			return {};
		}
		const size_t serverEnd = s.find(L'\\', 2);
		if (serverEnd == std::wstring::npos || serverEnd == 2) {
			return {};
		}
		const size_t shareEnd = s.find(L'\\', serverEnd + 1);
		const size_t shareLen = (shareEnd == std::wstring::npos ? s.size() : shareEnd) - (serverEnd + 1);
		if (shareLen == 0) {
			return {};
		}
		return s.substr(0, serverEnd + 1 + shareLen) + L"\\";
	}
	return {};
}

std::string formatChecksLine(const std::vector<WinCheck> &checks)
{
	std::string out;
	for (const WinCheck &c : checks) {
		if (!out.empty()) {
			out += ", ";
		}
		out += cleanText(c.id, 32);
		out += c.ok ? " ok" : " attention";
	}
	return out;
}

// ---- GPU and encoders ------------------------------------------------------------------------------------------------

GpuVendor vendorFromPciId(uint32_t id)
{
	switch (id) {
	case 0x10DE:
		return GpuVendor::Nvidia;
	case 0x1002:
	case 0x1022:
		return GpuVendor::Amd;
	case 0x8086:
		return GpuVendor::Intel;
	default:
		return GpuVendor::Other;
	}
}

std::optional<Encoder> classifyEncoder(std::string_view id, std::string_view codec)
{
	if (id.empty() || id.size() > 128) {
		return std::nullopt;
	}
	std::optional<Codec> c;
	if (codec == "h264") {
		c = Codec::H264;
	} else if (codec == "hevc") {
		c = Codec::Hevc;
	} else if (codec == "av1") {
		c = Codec::Av1;
	}
	if (!c) {
		return std::nullopt;
	}

	if (id == "obs_x264") {
		return c == Codec::H264 ? std::optional<Encoder>(Encoder::X264) : std::nullopt;
	}

	const bool nv = id.find("nvenc") != std::string_view::npos;
	const bool amf = id.find("amf") != std::string_view::npos;
	const bool qsv = id.find("qsv") != std::string_view::npos;
	if (static_cast<int>(nv) + static_cast<int>(amf) + static_cast<int>(qsv) != 1) {
		return std::nullopt;
	}
	const EncoderFamily family = nv ? EncoderFamily::Nvenc : amf ? EncoderFamily::Amf : EncoderFamily::Qsv;
	for (const EncoderInfo &info : kEncoderTable) {
		if (info.family == family && info.codec == *c) {
			return info.encoder;
		}
	}
	return std::nullopt;
}

bool nvmlMatchesAdapter(uint32_t nvmlPciDeviceId, uint32_t nvmlPciSubSystemId, uint32_t dxgiVendorId,
			uint32_t dxgiDeviceId, uint32_t dxgiSubSysId)
{
	if ((nvmlPciDeviceId & 0xFFFF) != dxgiVendorId || (nvmlPciDeviceId >> 16) != dxgiDeviceId) {
		return false;
	}
	return dxgiSubSysId == 0 || dxgiSubSysId == nvmlPciSubSystemId;
}

std::optional<GpuEngineInstance> parseGpuEngineInstance(std::wstring_view s)
{
	if (s.empty() || s.size() > 256) {
		return std::nullopt;
	}
	for (wchar_t ch : s) {
		if (ch < 0x20 || ch > 0x7E) {
			return std::nullopt;
		}
	}
	GpuEngineInstance out;
	size_t pos = 0;
	uint32_t high = 0;
	if (!expect(s, pos, L"pid_") || !decimal(s, pos, out.pid) || !expect(s, pos, L"_luid_") ||
	    !hex32(s, pos, high) || !expect(s, pos, L"_") || !hex32(s, pos, out.luid.low) ||
	    !expect(s, pos, L"_phys_") || !decimal(s, pos, out.phys) || !expect(s, pos, L"_eng_") ||
	    !decimal(s, pos, out.eng) || !expect(s, pos, L"_engtype_")) {
		return std::nullopt;
	}
	out.luid.high = static_cast<int32_t>(high);
	for (; pos < s.size(); ++pos) {
		out.engType.push_back(static_cast<char>(s[pos]));
	}
	return out;
}

std::optional<double> gpuUtilization(const std::vector<std::pair<std::wstring, double>> &instances,
				     const AdapterLuid &adapter)
{
	std::map<std::pair<uint32_t, uint32_t>, double> perEngine; // (phys, eng) -> sum over processes
	for (const auto &[name, value] : instances) {
		if (!std::isfinite(value) || value < 0) {
			continue;
		}
		const auto inst = parseGpuEngineInstance(name);
		if (!inst || !(inst->luid == adapter)) {
			continue;
		}
		perEngine[{inst->phys, inst->eng}] += value;
	}
	if (perEngine.empty()) {
		return std::nullopt;
	}
	double busiest = 0;
	for (const auto &[engine, sum] : perEngine) {
		busiest = std::max(busiest, sum);
	}
	return std::min(busiest, 100.0);
}

// ---- Live stats ------------------------------------------------------------------------------------------------------

Sample toSample(const StatsSample *prev, const StatsSample &cur)
{
	Sample s;
	if (prev) {
		s.renderLagged = counterDelta(prev->renderLagged, cur.renderLagged);
		s.renderTotal = counterDelta(prev->renderTotal, cur.renderTotal);
		s.encodeSkipped = counterDelta(prev->encodeSkipped, cur.encodeSkipped);
		s.encodeTotal = counterDelta(prev->encodeTotal, cur.encodeTotal);
		s.netDropped = counterDelta(prev->netDropped, cur.netDropped);
		s.netTotal = counterDelta(prev->netTotal, cur.netTotal);
	}
	s.avgFrameTimeNs = cur.avgFrameTimeNs;
	s.frameIntervalNs = cur.frameIntervalNs;
	s.gpuUtil = cur.gpuUtil;
	s.gpuTempC = cur.gpuTempC;
	s.vramUsedMB = cur.vramUsedMB.value_or(0.0);
	s.vramBudgetMB = cur.vramBudgetMB.value_or(0.0);
	s.browserSourcesActive = cur.browserSourcesActive;
	return s;
}

// ---- Facts line ------------------------------------------------------------------------------------------------------

std::string cleanText(std::string_view s, size_t maxLen)
{
	std::string out;
	out.reserve(std::min(s.size(), maxLen));
	for (char ch : s) {
		if (out.size() >= maxLen) {
			break;
		}
		const auto u = static_cast<unsigned char>(ch);
		if (u == '"' || u == '\\') {
			out.push_back('\'');
		} else if (u < 0x20 || u > 0x7E) {
			out.push_back('?');
		} else {
			out.push_back(ch);
		}
	}
	return out;
}

std::string formatFactsLine(const PcFacts &f, const FactsLogExtra &x)
{
	std::string enc;
	for (Encoder e : f.encoders) {
		if (!enc.empty()) {
			enc += ",";
		}
		enc += encoderId(e);
	}
	if (enc.empty()) {
		enc = "none";
	}
	std::string tested;
	if (x.encoderTestSkipped) {
		tested = "skipped";
	} else {
		tested = fmt("%u/%u", x.encodersTested - std::min(x.encodersTestFailed, x.encodersTested),
			     x.encodersTested);
	}
	const std::string src = x.adapterSource.empty() ? std::string("none") : cleanText(x.adapterSource, 16);
	return "[performance-guard] facts gpu=\"" + cleanText(f.gpuName, 128) + "\" vendor=" + vendorId(f.gpuVendor) +
	       fmt(" vramMB=%u cpuCores=%u cpuThreads=%u ramMB=%u", f.vramMB, f.cpuCores, f.cpuThreads, f.ramMB) +
	       " encoders=" + enc + " tested=" + tested + " adapter=" + src +
	       fmt(" probe_ms=%llu", static_cast<unsigned long long>(x.probeMs));
}

} // namespace cf::guard
