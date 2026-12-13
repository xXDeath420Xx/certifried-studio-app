#include "windows-checks.hpp"

#include "pinned-thread.hpp"
#include "win-util.hpp"

#include <windows.h>
#include <powrprof.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>

namespace cf::guard {
namespace {

// The real free-space call: the volume mount point the path belongs to (a folder that mounts another disk counts as
// that disk; GetVolumePathNameW), falling back to the root from the text, then that volume's free space. Runs on the
// disk worker only.
bool realFreeSpace(const std::wstring &path, const std::wstring &volumeRoot, DiskSpace &out)
{
	// No "insert a disk" or "drive not ready" dialogs for an empty card reader or a removed USB drive.
	DWORD oldMode = 0;
	SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &oldMode);
	std::wstring volume = volumeRoot;
	std::wstring buf(32768, L'\0');
	if (GetVolumePathNameW(path.c_str(), buf.data(), static_cast<DWORD>(buf.size()))) {
		buf.resize(wcsnlen(buf.c_str(), buf.size()));
		if (!buf.empty()) {
			volume = buf;
		}
	}
	ULARGE_INTEGER freeToCaller{}, total{}, totalFree{};
	BOOL ok = GetDiskFreeSpaceExW(volume.c_str(), &freeToCaller, &total, &totalFree);
	if (!ok && volume != volumeRoot) {
		ok = GetDiskFreeSpaceExW(volumeRoot.c_str(), &freeToCaller, &total, &totalFree);
	}
	SetThreadErrorMode(oldMode, nullptr);
	if (!ok) {
		return false;
	}
	out.freeBytes = freeToCaller.QuadPart;
	out.totalBytes = total.QuadPart;
	return true;
}

struct DiskState {
	std::mutex m;
	std::condition_variable cv;
	bool done = false;
	bool ok = false;
	DiskSpace space;
};

std::atomic<bool> g_diskInFlight{false};

} // namespace

std::optional<uint32_t> readRegistryDword(bool localMachine, const wchar_t *subKey, const wchar_t *valueName)
{
	try {
		// Any type is read (into a small buffer) and judged by registryDword(): a value of another type or size is
		// "not a DWORD", never coerced. A larger value answers ERROR_MORE_DATA: not a DWORD either.
		alignas(8) unsigned char data[16] = {};
		DWORD type = REG_NONE;
		DWORD size = sizeof(data);
		const LSTATUS st = RegGetValueW(localMachine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER, subKey,
						valueName, RRF_RT_ANY | RRF_NOEXPAND | RRF_SUBKEY_WOW6464KEY, &type,
						data, &size);
		if (st != ERROR_SUCCESS) {
			return std::nullopt;
		}
		return registryDword(type, data, size);
	} catch (...) {
		return std::nullopt;
	}
}

std::optional<std::string> activePowerScheme(std::string *friendlyName)
{
	try {
		GUID *active = nullptr;
		if (PowerGetActiveScheme(nullptr, &active) != ERROR_SUCCESS || !active) {
			return std::nullopt;
		}
		const GUID g = *active;
		if (friendlyName) {
			friendlyName->clear();
			DWORD bytes = 0;
			if (PowerReadFriendlyName(nullptr, active, nullptr, nullptr, nullptr, &bytes) ==
				    ERROR_SUCCESS &&
			    bytes > 0 && bytes <= 1024) {
				std::wstring name(bytes / sizeof(wchar_t) + 1, L'\0');
				DWORD size = bytes;
				if (PowerReadFriendlyName(nullptr, active, nullptr, nullptr,
							  reinterpret_cast<UCHAR *>(name.data()),
							  &size) == ERROR_SUCCESS) {
					*friendlyName = narrow(name.c_str(), name.size());
				}
			}
		}
		LocalFree(active);
		char buf[40];
		std::snprintf(buf, sizeof(buf), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
			      static_cast<unsigned long>(g.Data1), g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2],
			      g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
		return std::string(buf);
	} catch (...) {
		return std::nullopt;
	}
}

DiskQuery queryDiskSpace(const std::wstring &path, std::chrono::milliseconds timeout, FreeSpaceFn fn)
{
	DiskQuery q;
	try {
		const std::wstring root = volumeRootOf(path);
		q.volume = narrow(root);
		if (root.empty()) {
			q.reason = path.empty() ? "no recording folder is set"
						: "the recording folder is not on a drive";
			return q;
		}
		bool expected = false;
		if (!g_diskInFlight.compare_exchange_strong(expected, true)) {
			q.reason = "an earlier check of the drive has not finished";
			return q;
		}
		auto state = std::make_shared<DiskState>();
		FreeSpaceFn call = fn ? fn : &realFreeSpace;
		const bool started = startPinnedThread([state, path, root, call]() {
			// However this ends, the next query may start a new check (never a permanent "busy").
			struct ClearInFlight {
				~ClearInFlight() { g_diskInFlight.store(false); }
			} clearInFlight;
			DiskSpace space;
			bool ok = false;
			try {
				ok = call(path, root, space);
			} catch (...) {
				ok = false;
			}
			// Cleared before the answer is handed over, so a query made right after this one returns can start.
			g_diskInFlight.store(false);
			{
				std::lock_guard<std::mutex> lock(state->m);
				state->done = true;
				state->ok = ok;
				state->space = space;
			}
			state->cv.notify_all();
		});
		if (!started) {
			g_diskInFlight.store(false);
			q.reason = "the drive could not be checked";
			return q;
		}
		std::unique_lock<std::mutex> lock(state->m);
		if (!state->cv.wait_for(lock, timeout, [&] { return state->done; })) {
			q.reason = "the drive did not answer in time";
			return q;
		}
		if (!state->ok) {
			q.reason = "the drive could not be read";
			return q;
		}
		q.space = state->space;
	} catch (...) {
		q.space.reset();
		q.reason = "the drive could not be read";
	}
	return q;
}

std::vector<WinCheck> systemChecks(const std::wstring &recordingPath, std::optional<uint64_t> umdVersion,
				   GpuVendor vendor)
{
	std::vector<WinCheck> out;
	try {
		out.push_back(hagsCheck(
			readRegistryDword(true, L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers", L"HwSchMode")));
		out.push_back(gameModeCheck(
			readRegistryDword(false, L"Software\\Microsoft\\GameBar", L"AutoGameModeEnabled")));
		out.push_back(
			gameDvrCheck(readRegistryDword(false, L"System\\GameConfigStore", L"GameDVR_Enabled"),
				     readRegistryDword(false, L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR",
						       L"HistoricalCaptureEnabled")));
		std::string planName;
		const auto plan = activePowerScheme(&planName);
		out.push_back(powerPlanCheck(plan, planName));
		const DiskQuery disk = queryDiskSpace(recordingPath);
		out.push_back(diskCheck(disk.space, disk.volume, disk.reason));
		out.push_back(driverCheck(umdVersion, vendor));
	} catch (...) {
	}
	return out;
}

} // namespace cf::guard
