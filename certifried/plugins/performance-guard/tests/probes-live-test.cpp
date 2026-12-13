// The OBS-free probes on the real machine (Task 3.2). Only what holds on every Windows PC is asserted (CI's runner has
// just WARP, no GPU counters and no NVIDIA driver); what was read is printed for the record. The free-space timeout and
// its single-flight rule are proved with a fake slow call, so nothing here touches the network.

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>

#include "check.hpp"
#include "dxgi-probe.hpp"
#include "nvml.hpp"
#include "pdh-gpu.hpp"
#include "pinned-thread.hpp"
#include "windows-checks.hpp"

using namespace cf::guard;
using namespace std::chrono_literals;

static bool contains(const std::string &s, const char *part)
{
	return s.find(part) != std::string::npos;
}

static std::vector<AdapterInfo> adapters()
{
	const std::vector<AdapterInfo> list = listAdapters();
	CHECK(!list.empty()); // DXGI always lists at least WARP (Microsoft Basic Render Driver)
	CHECK(list.size() <= kMaxAdapters);
	std::set<std::pair<int32_t, uint32_t>> luids;
	for (const AdapterInfo &a : list) {
		std::printf(
			"adapter %u: \"%s\" vendor=%04x device=%04x subsys=%08x dedicated=%lluMB software=%d umd=%s\n",
			a.index, a.name.c_str(), a.vendorId, a.deviceId, a.subSysId,
			static_cast<unsigned long long>(a.dedicatedVideoBytes / (1024 * 1024)), a.software ? 1 : 0,
			a.umdVersion ? formatDriverVersion(*a.umdVersion).c_str() : "n/a");
		CHECK(!a.name.empty());
		CHECK(luids.insert({a.luid.high, a.luid.low}).second); // LUIDs are unique
		const auto byLuid = adapterByLuid(a.luid);
		CHECK(byLuid && byLuid->name == a.name && byLuid->index == a.index);
		const auto byIndex = adapterByIndex(a.index);
		CHECK(byIndex && byIndex->luid == a.luid);
	}
	CHECK(!adapterByIndex(static_cast<uint32_t>(kMaxAdapters)));
	CHECK(!adapterByLuid(AdapterLuid{0x7fffffff, 0xfffffff0u}));
	return list;
}

static void videoMemory(const std::vector<AdapterInfo> &list)
{
	VideoMemoryReader reader(list.front().luid);
	const auto m = reader.read();
	if (m) {
		std::printf("video memory on adapter 0: used %.0f MB of a %.0f MB budget\n", m->usedMB, m->budgetMB);
		CHECK(std::isfinite(m->usedMB) && m->usedMB >= 0 && std::isfinite(m->budgetMB) && m->budgetMB >= 0);
	} else {
		std::printf("video memory on adapter 0: not available\n");
	}
	VideoMemoryReader none(AdapterLuid{0x7fffffff, 0xfffffff0u});
	CHECK(!none.read()); // no such adapter: "not available", no crash
}

static void gpuUtil(const std::vector<AdapterInfo> &list)
{
	PdhGpu pdh;
	std::printf("pdh: %s\n", pdh.available() ? "counter added" : "not available");
	CHECK(!pdh.utilization(list.front().luid)); // the first reading only primes the rate
	std::this_thread::sleep_for(1100ms);
	for (const AdapterInfo &a : list) {
		const auto u = pdh.utilization(a.luid);
		std::printf("gpu utilisation on \"%s\": %s\n", a.name.c_str(),
			    u ? std::to_string(*u).c_str() : "not available");
		if (u) {
			CHECK(*u >= 0.0 && *u <= 100.0);
		}
	}
}

static void temperature(const std::vector<AdapterInfo> &list)
{
	Nvml nvml;
	std::printf("nvml: %s\n", nvml.available() ? "loaded" : "not available");
	for (const AdapterInfo &a : list) {
		const auto t = nvml.temperatureC(a.vendorId, a.deviceId, a.subSysId);
		std::printf("temperature of \"%s\": %s\n", a.name.c_str(),
			    t ? std::to_string(*t).c_str() : "not available");
		if (a.vendorId != 0x10DE) {
			CHECK(!t); // only an NVIDIA GPU matches NVML's devices
		} else if (nvml.available()) {
			CHECK(t && *t > 0 && *t <= 150); // NVIDIA driver present: its own GPU must read
		}
	}
}

static void registryAndPower()
{
	// A DWORD every Windows 10/11 has.
	const auto major = readRegistryDword(true, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
					     L"CurrentMajorVersionNumber");
	CHECK(major && *major >= 10);
	CHECK(!readRegistryDword(true, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"NoSuchValueCfGuard"));
	CHECK(!readRegistryDword(false, L"Software\\NoSuchKeyCfGuard\\x", L"y"));
	// A string value is not a DWORD: not available, not garbage.
	CHECK(!readRegistryDword(true, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ProductName"));

	std::string name;
	const auto plan = activePowerScheme(&name);
	std::printf("power plan: %s \"%s\"\n", plan ? plan->c_str() : "n/a", name.c_str());
	CHECK(plan && plan->size() == 36 && (*plan)[8] == '-' && (*plan)[13] == '-');
	for (char c : *plan) {
		CHECK(c == '-' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
	}
}

static std::atomic<int> g_slowCalls{0};

static bool slowFreeSpace(const std::wstring &, const std::wstring &, DiskSpace &out)
{
	++g_slowCalls;
	std::this_thread::sleep_for(1500ms);
	out.freeBytes = 1;
	out.totalBytes = 2;
	return true;
}

static bool fastFreeSpace(const std::wstring &, const std::wstring &root, DiskSpace &out)
{
	if (root != L"Z:\\") {
		return false;
	}
	out.freeBytes = 50 * kGiB;
	out.totalBytes = 100 * kGiB;
	return true;
}

static bool throwingFreeSpace(const std::wstring &, const std::wstring &, DiskSpace &)
{
	throw std::runtime_error("driver blew up");
}

static void diskSpace()
{
	// The real call on the system drive.
	wchar_t windir[MAX_PATH] = {};
	CHECK(GetWindowsDirectoryW(windir, MAX_PATH) > 0);
	const DiskQuery sys = queryDiskSpace(windir);
	std::printf("free space on %s: %s\n", sys.volume.c_str(),
		    sys.space ? std::to_string(sys.space->freeBytes / kGiB).append(" GiB").c_str()
			      : sys.reason.c_str());
	CHECK(sys.space && sys.space->totalBytes > 0 && sys.space->freeBytes <= sys.space->totalBytes);
	CHECK(sys.volume.size() == 3 && sys.volume[1] == ':' && sys.reason.empty());
	// A folder that does not exist on a drive that does: the drive's free space.
	const DiskQuery missing = queryDiskSpace(std::wstring(windir).substr(0, 3) + L"NoSuchFolderCfGuard\\sub");
	CHECK(missing.space);

	// No volume in the path: answered at once, nothing started.
	const DiskQuery empty = queryDiskSpace(L"");
	CHECK(!empty.space && contains(empty.reason, "no recording folder"));
	const DiskQuery relative = queryDiskSpace(L"videos\\obs");
	CHECK(!relative.space && contains(relative.reason, "not on a drive"));

	// A drive that does not answer: given up after the timeout, without waiting for the call.
	auto t0 = std::chrono::steady_clock::now();
	const DiskQuery slow = queryDiskSpace(L"\\\\nas\\recordings\\obs", 200ms, &slowFreeSpace);
	auto took = std::chrono::steady_clock::now() - t0;
	CHECK(!slow.space && contains(slow.reason, "did not answer"));
	CHECK(slow.volume == "\\\\nas\\recordings\\");
	CHECK(took < 1000ms);
	// While that call is still running, the next query starts nothing and answers at once.
	t0 = std::chrono::steady_clock::now();
	const DiskQuery busy = queryDiskSpace(L"Z:\\rec", 200ms, &fastFreeSpace);
	took = std::chrono::steady_clock::now() - t0;
	CHECK(!busy.space && contains(busy.reason, "has not finished") && took < 500ms);
	CHECK(g_slowCalls.load() == 1);
	// Once it has finished, checks work again (never a permanent "busy"). Polled, not a guessed sleep.
	DiskQuery again;
	const auto deadline = std::chrono::steady_clock::now() + 10s;
	do {
		std::this_thread::sleep_for(100ms);
		again = queryDiskSpace(L"Z:\\rec", 1000ms, &fastFreeSpace);
	} while (!again.space && contains(again.reason, "has not finished") &&
		 std::chrono::steady_clock::now() < deadline);
	CHECK(again.space && again.space->freeBytes == 50 * kGiB && again.volume == "Z:\\");
	CHECK(g_slowCalls.load() == 1); // the abandoned call was never started twice

	// A call that fails or throws: "could not be read", and the next one still runs.
	const DiskQuery failed = queryDiskSpace(L"Y:\\rec", 1000ms, &fastFreeSpace);
	CHECK(!failed.space && contains(failed.reason, "could not be read"));
	const DiskQuery threw = queryDiskSpace(L"Y:\\rec", 1000ms, &throwingFreeSpace);
	CHECK(!threw.space && contains(threw.reason, "could not be read"));
	// The worker clears its in-flight mark before it answers, so back-to-back queries both run.
	CHECK(queryDiskSpace(L"Z:\\", 1000ms, &fastFreeSpace).space);
}

static void checks()
{
	wchar_t windir[MAX_PATH] = {};
	GetWindowsDirectoryW(windir, MAX_PATH);
	const std::vector<WinCheck> all = systemChecks(windir, std::nullopt, GpuVendor::Other);
	const char *ids[] = {"hags", "game_mode", "game_dvr", "power_plan", "disk", "driver"};
	CHECK(all.size() == 6);
	for (size_t i = 0; i < all.size() && i < 6; ++i) {
		std::printf("check %s: %s - %s\n", all[i].id.c_str(), all[i].ok ? "ok" : "attention",
			    all[i].text.c_str());
		CHECK(all[i].id == ids[i]);
		CHECK(all[i].settingsUri == settingsUriFor(ids[i]));
		CHECK(!all[i].text.empty());
	}
	if (all.size() == 6) {
		CHECK(contains(all[4].text, "GB free"));
	}
}

static void pinnedThread()
{
	std::atomic<bool> ran{false};
	HANDLE h = nullptr;
	CHECK(startPinnedThread([&ran]() { ran = true; }, &h));
	CHECK(h && WaitForSingleObject(h, 5000) == WAIT_OBJECT_0);
	CHECK(ran.load());
	if (h) {
		CloseHandle(h);
	}
	// An exception inside ends the thread quietly.
	h = nullptr;
	CHECK(startPinnedThread([]() { throw std::runtime_error("boom"); }, &h));
	CHECK(h && WaitForSingleObject(h, 5000) == WAIT_OBJECT_0);
	if (h) {
		CloseHandle(h);
	}
	CHECK(!startPinnedThread(std::function<void()>{}));
}

int main()
{
	const std::vector<AdapterInfo> list = adapters();
	if (!list.empty()) {
		videoMemory(list);
		gpuUtil(list);
		temperature(list);
	}
	registryAndPower();
	diskSpace();
	checks();
	pinnedThread();
	return CHECK_RESULT();
}
