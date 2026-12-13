// Windows checks' parsing helpers (Task 3.2): the ms-settings mapping, free-space percentage math, the driver version
// from a LARGE_INTEGER, each check's verdict for every registry state, and the volume a recording path lives on.

#include <windows.h>

#include <cmath>
#include <string>

#include "check.hpp"
#include "probe-rules.hpp"

using namespace cf::guard;

static bool contains(const std::string &s, const char *part)
{
	return s.find(part) != std::string::npos;
}

static void settingsMapping()
{
	CHECK(std::string(settingsUriFor(kCheckHags)) == "ms-settings:display-advancedgraphics");
	CHECK(std::string(settingsUriFor(kCheckGameMode)) == "ms-settings:gaming-gamemode");
	CHECK(std::string(settingsUriFor(kCheckGameDvr)) == "ms-settings:gaming-gamebar");
	CHECK(std::string(settingsUriFor(kCheckPowerPlan)) == "ms-settings:powersleep");
	CHECK(std::string(settingsUriFor(kCheckDisk)) == "ms-settings:storagesense");
	CHECK(std::string(settingsUriFor(kCheckDriver)).empty());
	CHECK(std::string(settingsUriFor("")).empty());
	CHECK(std::string(settingsUriFor("HAGS")).empty()); // exact ids only

	// Every check carries its own id and link, whatever the reading.
	CHECK(hagsCheck(2).settingsUri == "ms-settings:display-advancedgraphics" && hagsCheck(2).id == "hags");
	CHECK(gameModeCheck(std::nullopt).settingsUri == "ms-settings:gaming-gamemode");
	CHECK(gameDvrCheck(1, 1).settingsUri == "ms-settings:gaming-gamebar" && gameDvrCheck(1, 1).id == "game_dvr");
	CHECK(gameDvrCheck(std::nullopt, std::nullopt).settingsUri == "ms-settings:gaming-gamebar");
	CHECK(powerPlanCheck(std::nullopt, "").settingsUri == "ms-settings:powersleep");
	CHECK(diskCheck(std::nullopt, "C:\\").settingsUri == "ms-settings:storagesense");
	CHECK(driverCheck(std::nullopt, GpuVendor::Other).settingsUri.empty());
}

static void freeSpaceMath()
{
	CHECK(freePercent(50, 200) && std::fabs(*freePercent(50, 200) - 25.0) < 1e-9);
	CHECK(freePercent(0, 200) && *freePercent(0, 200) == 0.0);
	CHECK(freePercent(200, 200) && *freePercent(200, 200) == 100.0);
	CHECK(!freePercent(1, 0));     // unknown size
	CHECK(!freePercent(201, 200)); // impossible reading
	// Big disks: no overflow (16 TB with 1.5 TB free).
	const uint64_t tb = 1024ull * kGiB;
	const auto big = freePercent(tb + tb / 2, 16 * tb);
	CHECK(big && std::fabs(*big - 9.375) < 1e-9);
	const auto huge = freePercent(UINT64_MAX / 2, UINT64_MAX);
	CHECK(huge && std::fabs(*huge - 50.0) < 1e-6);

	// The verdict: at least 10 GiB free is ok, whatever the percentage.
	const WinCheck low = diskCheck(DiskSpace{kDiskMinFreeBytes - 1, 100 * kGiB}, "D:\\");
	CHECK(!low.ok && low.id == "disk");
	CHECK(contains(low.text, "D:\\") && contains(low.text, "10.0 GB free") && contains(low.text, "(10%)"));
	const WinCheck edge = diskCheck(DiskSpace{kDiskMinFreeBytes, 100 * kGiB}, "D:\\");
	CHECK(edge.ok);
	const WinCheck bigFree = diskCheck(DiskSpace{tb + tb / 2, 16 * tb}, "E:\\");
	CHECK(bigFree.ok && contains(bigFree.text, "1536.0 GB free") && contains(bigFree.text, "(9%)"));
	// Not readable: ok (no false alarm), and says why.
	const WinCheck none = diskCheck(std::nullopt, "\\\\nas\\rec\\", "the drive did not answer in time");
	CHECK(none.ok && contains(none.text, "not available") && contains(none.text, "did not answer"));
	const WinCheck nolabel = diskCheck(std::nullopt, "");
	CHECK(nolabel.ok && contains(nolabel.text, "not available"));
	// Total unknown but free known: still judged on free space.
	CHECK(!diskCheck(DiskSpace{kGiB, 0}, "C:\\").ok);
}

static void driverVersion()
{
	// 32.0.15.6094, the way DXGI hands it back: HighPart = aa<<16 | bb, LowPart = ccccc<<16 | ddddd.
	LARGE_INTEGER umd;
	umd.HighPart = (32 << 16) | 0;
	umd.LowPart = (15u << 16) | 6094u;
	CHECK(formatDriverVersion(static_cast<uint64_t>(umd.QuadPart)) == "32.0.15.6094");
	CHECK(nvidiaDriverVersion(static_cast<uint64_t>(umd.QuadPart)) == "560.94");

	// AMD style 31.0.24033.1003 (fields up to 65535 must not be cut).
	umd.HighPart = (31 << 16) | 0;
	umd.LowPart = (24033u << 16) | 1003u;
	CHECK(formatDriverVersion(static_cast<uint64_t>(umd.QuadPart)) == "31.0.24033.1003");

	// Every field at its maximum: HighPart is signed, the result must not be.
	umd.HighPart = static_cast<LONG>(0xFFFFFFFFu);
	umd.LowPart = 0xFFFFFFFFu;
	CHECK(formatDriverVersion(static_cast<uint64_t>(umd.QuadPart)) == "65535.65535.65535.65535");

	// NVIDIA numbering keeps leading zeros of the minor part: 31.0.15.5222 -> 552.22, x.x.10.0105 -> 001.05.
	umd.HighPart = (31 << 16) | 0;
	umd.LowPart = (15u << 16) | 5222u;
	CHECK(nvidiaDriverVersion(static_cast<uint64_t>(umd.QuadPart)) == "552.22");
	umd.LowPart = (10u << 16) | 105u;
	CHECK(nvidiaDriverVersion(static_cast<uint64_t>(umd.QuadPart)) == "001.05");

	umd.HighPart = (32 << 16) | 0;
	umd.LowPart = (15u << 16) | 6094u;
	const WinCheck nv = driverCheck(static_cast<uint64_t>(umd.QuadPart), GpuVendor::Nvidia);
	CHECK(nv.ok && nv.id == "driver" && contains(nv.text, "560.94") && contains(nv.text, "32.0.15.6094"));
	const WinCheck amd = driverCheck(static_cast<uint64_t>(umd.QuadPart), GpuVendor::Amd);
	CHECK(amd.ok && contains(amd.text, "32.0.15.6094") && !contains(amd.text, "560.94"));
	const WinCheck unknown = driverCheck(std::nullopt, GpuVendor::Nvidia);
	CHECK(unknown.ok && contains(unknown.text, "not available"));
}

static void registryVerdicts()
{
	// HAGS: OBS warns when it is on, so on is "worth a look".
	CHECK(!hagsCheck(2).ok && contains(hagsCheck(2).text, "on"));
	CHECK(hagsCheck(1).ok && contains(hagsCheck(1).text, "off"));
	CHECK(hagsCheck(std::nullopt).ok && contains(hagsCheck(std::nullopt).text, "not available"));
	CHECK(hagsCheck(7).ok && contains(hagsCheck(7).text, "not available")); // unknown value: no guess

	// Game Mode: on (or Windows' default, absent) is ok.
	CHECK(gameModeCheck(1).ok);
	CHECK(gameModeCheck(std::nullopt).ok && contains(gameModeCheck(std::nullopt).text, "on"));
	CHECK(!gameModeCheck(0).ok && contains(gameModeCheck(0).text, "off"));

	// Game DVR: recording in the background costs GPU time.
	// Game Bar (ruling R36): only background recording (HistoricalCaptureEnabled == 1) is worth a look.
	const WinCheck rec = gameDvrCheck(1, 1);
	CHECK(!rec.ok && contains(rec.text, "background recording is on") && contains(rec.text, "GPU"));
	CHECK(contains(rec.text, "captures are allowed"));
	CHECK(gameDvrCheck(1, 0).ok); // the owner's PC: captures allowed, background recording off
	CHECK(contains(gameDvrCheck(1, 0).text, "background recording is off") &&
	      contains(gameDvrCheck(1, 0).text, "captures are allowed"));
	CHECK(gameDvrCheck(0, 0).ok && contains(gameDvrCheck(0, 0).text, "captures are off"));
	CHECK(gameDvrCheck(1, std::nullopt).ok);            // value missing (or not a DWORD): ok
	CHECK(gameDvrCheck(std::nullopt, std::nullopt).ok); // nothing readable: ok, no capture remark
	CHECK(!contains(gameDvrCheck(std::nullopt, std::nullopt).text, "captures"));
	CHECK(gameDvrCheck(1, 2).ok);  // only exactly 1 means on
	CHECK(!gameDvrCheck(0, 1).ok); // background recording on decides even with captures off

	// Wrong type through the registry reader's parser: never a DWORD, so the Game Bar verdict is ok.
	const uint32_t one = 1;
	CHECK(registryDword(kRegDword, &one, sizeof(one)) == 1u);
	CHECK(!registryDword(1 /* REG_SZ */, L"1", 4));
	CHECK(!registryDword(5 /* REG_DWORD_BIG_ENDIAN */, &one, sizeof(one)));
	const uint64_t qword = 1;
	CHECK(!registryDword(11 /* REG_QWORD */, &qword, sizeof(qword)));
	CHECK(!registryDword(kRegDword, &qword, sizeof(qword))); // DWORD type with the wrong size
	CHECK(!registryDword(kRegDword, &one, 2));
	CHECK(!registryDword(kRegDword, nullptr, 4));
	CHECK(gameDvrCheck(1, registryDword(1, L"1", 4)).ok);
	CHECK(!gameDvrCheck(1, registryDword(kRegDword, &one, sizeof(one))).ok);

	// Power plan: only Power saver is not ok; unknown custom plans are named.
	CHECK(!powerPlanCheck(std::string(kPowerSaverGuid), "Power saver").ok);
	CHECK(powerPlanCheck(std::string(kBalancedGuid), "Balanced").ok);
	CHECK(powerPlanCheck(std::string(kHighPerformanceGuid), "").ok);
	CHECK(contains(powerPlanCheck(std::string(kHighPerformanceGuid), "").text, "High performance"));
	CHECK(contains(powerPlanCheck(std::string(kUltimateGuid), "").text, "Ultimate performance"));
	const WinCheck custom = powerPlanCheck(std::string("11111111-2222-3333-4444-555555555555"), "My \"plan\"\x01");
	CHECK(custom.ok && contains(custom.text, "My 'plan'?"));
	CHECK(powerPlanCheck(std::nullopt, "").ok && contains(powerPlanCheck(std::nullopt, "").text, "not available"));
	// A localized friendly name of a known plan is not trusted for the verdict: the GUID decides.
	CHECK(!powerPlanCheck(std::string(kPowerSaverGuid), "Energiesparmodus").ok);

	// Every text is a plain sentence ending with a period.
	for (const WinCheck &c : {hagsCheck(2), hagsCheck(1), gameModeCheck(0), gameDvrCheck(1, 1), gameDvrCheck(1, 0),
				  powerPlanCheck(std::string(kBalancedGuid), "Balanced"),
				  diskCheck(std::nullopt, "C:\\"), driverCheck(std::nullopt, GpuVendor::Intel)}) {
		CHECK(!c.text.empty() && c.text.back() == '.');
	}
}

static void volumeRoots()
{
	CHECK(volumeRootOf(L"C:\\Users\\me\\Videos") == L"C:\\");
	CHECK(volumeRootOf(L"d:/rec/") == L"D:\\");
	CHECK(volumeRootOf(L"E:") == L"E:\\");
	CHECK(volumeRootOf(L"\\\\nas\\recordings\\obs") == L"\\\\nas\\recordings\\");
	CHECK(volumeRootOf(L"//nas/recordings") == L"\\\\nas\\recordings\\");
	CHECK(volumeRootOf(L"\\\\?\\C:\\long\\path") == L"C:\\");
	CHECK(volumeRootOf(L"\\\\?\\UNC\\nas\\share\\x") == L"\\\\nas\\share\\");

	CHECK(volumeRootOf(L"").empty());
	CHECK(volumeRootOf(L"relative\\folder").empty());
	CHECK(volumeRootOf(L"\\rooted\\no\\drive").empty());
	CHECK(volumeRootOf(L"C:relative").empty());
	CHECK(volumeRootOf(L"\\\\.\\COM1").empty());
	CHECK(volumeRootOf(L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume1\\x").empty());
	CHECK(volumeRootOf(L"\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\").empty());
	CHECK(volumeRootOf(L"\\\\nas").empty());                   // no share
	CHECK(volumeRootOf(L"\\\\nas\\").empty());                 // empty share
	CHECK(volumeRootOf(L"\\\\\\share").empty());               // empty server
	CHECK(volumeRootOf(L"1:\\x").empty());                     // not a drive letter
	CHECK(volumeRootOf(std::wstring(L"C:\\a\0b", 6)).empty()); // embedded NUL
	CHECK(volumeRootOf(L"C:\\rec\\file.mkv:stream").empty());  // alternate data stream
	CHECK(volumeRootOf(L"\\\\nas\\sh:are\\x").empty());
	CHECK(volumeRootOf(std::wstring(40000, L'a')).empty());
	CHECK(volumeRootOf(L"C:\\" + std::wstring(40000, L'a')).empty()); // overlong
}

static void checksLine()
{
	const std::string line = formatChecksLine({hagsCheck(2), gameModeCheck(1), diskCheck(std::nullopt, "")});
	CHECK(line == "hags attention, game_mode ok, disk ok");
	CHECK(formatChecksLine({}).empty());
}

int main()
{
	settingsMapping();
	freeSpaceMath();
	driverVersion();
	registryVerdicts();
	volumeRoots();
	checksLine();
	return CHECK_RESULT();
}
