// Task 3.4: the plugins view's rules (third-party = outside the app folder, declared OBS version, modules the crash logs
// name) and the GPU priority explanation's rules (what OBS's log says, when "Restart elevated" is offered).

#include <windows.h>

#include <algorithm>
#include <string>
#include <vector>

#include "check.hpp"
#include "plugin-rules.hpp"

using namespace cf::guard;

static bool has(const std::vector<std::string> &v, const std::string &s)
{
	return std::find(v.begin(), v.end(), s) != v.end();
}

static void paths()
{
	CHECK(normalizePath(L"C:/Program Files/X/") == L"C:\\Program Files\\X");
	CHECK(normalizePath(L"\\\\?\\C:\\A\\B\\\\") == L"C:\\A\\B");
	CHECK(normalizePath(L"C:\\") == L"C:\\");
	CHECK(normalizePath(L"C:/") == L"C:\\");

	const std::wstring app = L"C:\\Users\\me\\AppData\\Local\\Programs\\CertiFried Studio App";
	CHECK(isUnderDir(app + L"\\obs-plugins\\64bit\\certifried-bridge.dll", app));
	// obs_get_module_binary_path gives forward slashes; case differs.
	CHECK(isUnderDir(L"c:/users/ME/appdata/local/programs/certifried studio app/obs-plugins/64bit/x.dll", app));
	CHECK(isUnderDir(L"C:\\Users\\me\\AppData\\Local\\Programs\\CERTIFRIED STUDIO APP\\bin\\64bit\\obs.dll",
			 app + L"\\"));
	// A sibling folder that starts with the same name, the folder itself, and elsewhere are not inside.
	CHECK(!isUnderDir(L"C:\\Users\\me\\AppData\\Local\\Programs\\CertiFried Studio App2\\x.dll", app));
	CHECK(!isUnderDir(app, app));
	CHECK(!isUnderDir(app + L"\\", app));
	CHECK(!isUnderDir(L"C:\\ProgramData\\obs-studio\\plugins\\obs-ndi\\bin\\64bit\\obs-ndi.dll", app));
	CHECK(!isUnderDir(L"C:\\Program Files\\obs-studio\\obs-plugins\\64bit\\x.dll", app));
	// Per-machine install.
	CHECK(isUnderDir(L"C:/Program Files/CertiFried Studio App/obs-plugins/64bit/x.dll",
			 L"C:\\Program Files\\CertiFried Studio App"));
	// No folder, a relative folder: nothing is inside.
	CHECK(!isUnderDir(L"C:\\x.dll", L""));
	CHECK(!isUnderDir(L"plugins\\x.dll", L"plugins"));
	// libobs gives the app's own modules relative to the exe folder (CI's first run listed 25 of them as third-party).
	const std::wstring exeDir = app + L"\\bin\\64bit";
	CHECK(!moduleIsThirdParty(L"../../obs-plugins/64bit/certifried-bridge.dll", exeDir, app));
	CHECK(!moduleIsThirdParty(L"..\\..\\obs-plugins\\64bit\\obs-ffmpeg.dll", exeDir, app));
	CHECK(!moduleIsThirdParty(app + L"\\obs-plugins\\64bit\\x.dll", exeDir, app));
	CHECK(moduleIsThirdParty(L"C:/ProgramData/obs-studio/plugins/obs-ndi/bin/64bit/obs-ndi.dll", exeDir, app));
	CHECK(moduleIsThirdParty(L"../../../CertiFried Studio App2/x.dll", exeDir, app)); // ".." out of the app folder
	CHECK(moduleIsThirdParty(L"", exeDir, app));
	// CI's second run: official modules came with 8.3 paths (C:\Users\RUNNER~1\...) while the app folder is long.
	{
		std::vector<wchar_t> buf(32768);
		const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
		std::vector<wchar_t> lb(32768);
		const DWORD ln = GetLongPathNameW(buf.data(), lb.data(), static_cast<DWORD>(lb.size()));
		const std::wstring longExe(lb.data(), ln);
		std::vector<wchar_t> sb(32768);
		const DWORD sn = GetShortPathNameW(longExe.c_str(), sb.data(), static_cast<DWORD>(sb.size()));
		const std::wstring shortExe = sn > 0 ? std::wstring(sb.data(), sn) : longExe;
		const std::wstring longDir = longExe.substr(0, longExe.find_last_of(L'\\'));
		const std::wstring longParent = longDir.substr(0, longDir.find_last_of(L'\\'));
		CHECK(n > 0 && ln > 0);
		CHECK(!moduleIsThirdParty(shortExe, longDir, longParent));
		std::printf("8.3 case: %s\n",
			    shortExe == longExe ? "no short names on this volume" : "short path checked");
	}
	// Unicode folder names compare case-insensitively too.
	CHECK(isUnderDir(L"D:\\\u00C9MISSION\\a.dll", L"d:\\\u00E9mission"));
}

static void versions()
{
	CHECK(formatApiVersion((33u << 24) | (0u << 16) | 3u) == "33.0.3");
	CHECK(formatApiVersion((30u << 24) | (2u << 16)) == "30.2.0");
	CHECK(formatApiVersion(0) == "unknown");
	CHECK(formatApiVersion(0xFFFFFFFFu) == "255.255.65535");
}

static void newest()
{
	std::vector<std::string> names = {
		"Crash 2026-12-01 10-00-00.txt", "Crash 2026-12-11 09-30-00.txt", "notes.txt",
		"Crash 2026-12-11 09-29-59.txt", "Crash 2025-01-01 00-00-00.txt", "Crash 2026-12-11 09-30-00.txt.bak"};
	const auto top = newestCrashLogs(names, 3);
	CHECK(top.size() == 3);
	CHECK(top.size() == 3 && top[0] == "Crash 2026-12-11 09-30-00.txt");
	CHECK(top.size() == 3 && top[1] == "Crash 2026-12-11 09-29-59.txt");
	CHECK(top.size() == 3 && top[2] == "Crash 2026-12-01 10-00-00.txt");
	CHECK(newestCrashLogs({}, 3).empty());
	CHECK(newestCrashLogs({"Crash 2026-12-01 10-00-00.txt"}, 3).size() == 1);
}

// A crash log as libobs/obs-win-crash-handler.c writes it (CRLF), trimmed.
static const char *kCrash =
	"Unhandled exception: c0000005\r\n"
	"Date/Time: 2026-12-11, 09:30:00\r\n"
	"Fault address: 7FFB12345678 (c:\\programdata\\obs-studio\\plugins\\bad-plugin\\bin\\64bit\\bad-plugin.dll)\r\n"
	"libobs version: 33.0.3 (64-bit)\r\n"
	"Windows version: 10.0 build 26100 (release: 24H2; revision: 1; 64-bit)\r\n"
	"CPU: Some CPU\r\n"
	"\r\n"
	"\r\n"
	"Thread 1A2B: video thread (Crashed)\r\n"
	"Stack            EIP              Arg0             Arg1             Arg2             Arg3             Address\r\n"
	"000000AAAAAAAAAA 00007FFB12345678 0000000000000000 0000000000000000 0000000000000000 0000000000000000 bad-plugin.dll!render_thing+0x18\r\n"
	"000000AAAAAAAAAB 00007FFB22222222 0000000000000000 0000000000000000 0000000000000000 0000000000000000 helper lib.dll!0x7ffb22222222\r\n"
	"000000AAAAAAAAAC 00007FFB33333333 0000000000000000 0000000000000000 0000000000000000 0000000000000000 obs.dll!obs_graphics_thread+0x1f\r\n"
	"000000AAAAAAAAAD 00007FFB44444444 0000000000000000 0000000000000000 0000000000000000 0000000000000000 <unknown>!0x7ffb44444444\r\n"
	"\r\n"
	"Thread 0F0F: audio\r\n"
	"Stack            EIP              Arg0             Arg1             Arg2             Arg3             Address\r\n"
	"000000BBBBBBBBBB 00007FFB55555555 0000000000000000 0000000000000000 0000000000000000 0000000000000000 idle-plugin.dll!wait+0x10\r\n"
	"\r\n"
	"Loaded modules:\r\n"
	"Base Address                      Module\r\n"
	"00007FFB00000000-00007FFB10000000 c:\\x\\other-plugin.dll\r\n";

static void crashModules()
{
	const auto m = crashLogModules(kCrash);
	CHECK(has(m, "bad-plugin.dll"));
	CHECK(has(m, "helper lib.dll")); // a module name with a space
	CHECK(has(m, "obs.dll"));
	CHECK(!has(m, "<unknown>"));
	CHECK(!has(m, "idle-plugin.dll"));                            // another thread
	CHECK(!has(m, "other-plugin.dll"));                           // the loaded-modules list
	CHECK(std::count(m.begin(), m.end(), "bad-plugin.dll") == 1); // fault + stack: once
	// LF only, upper case in the file: still found, returned in lower case.
	std::string lf = kCrash;
	lf.erase(std::remove(lf.begin(), lf.end(), '\r'), lf.end());
	for (size_t at = lf.find("bad-plugin.dll!"); at != std::string::npos; at = lf.find("bad-plugin.dll!", at + 1)) {
		lf.replace(at, 14, "BAD-PLUGIN.DLL");
	}
	const auto m2 = crashLogModules(lf);
	CHECK(has(m2, "bad-plugin.dll") && has(m2, "obs.dll"));
	// Not a crash log, empty, junk: nothing.
	CHECK(crashLogModules("").empty());
	CHECK(crashLogModules("hello\r\nThread 1: x (Crashed)\r\n").empty());
	CHECK(crashLogModules(std::string(100000, '!')).empty());
	// A fault in a module with no stack section still counts.
	CHECK(has(crashLogModules("Unhandled exception: c0000005\r\nFault address: 1 (c:\\a\\b\\only.dll)\r\n"),
		  "only.dll"));
	// Bounded however long the stack is.
	std::string big = "Unhandled exception: c0000005\r\nThread 1: (Crashed)\r\nStack x\r\n";
	for (int i = 0; i < 5000; ++i) {
		big += "0 0 0 0 0 0 m" + std::to_string(i) + ".dll!f+0x1\r\n";
	}
	CHECK(crashLogModules(big).size() == kCrashModulesMax);
}

static void gpuPriority()
{
	CHECK(gpuPriorityFromLog("10:00:00.000: D3D11 GPU priority setup success\n") == GpuPriority::Success);
	CHECK(gpuPriorityFromLog("10:00:00.000: D3D11 GPU priority setup failed (not admin?)\r\n") ==
	      GpuPriority::FailedNoAdmin);
	CHECK(gpuPriorityFromLog("10:00:00.000: D3D11 loaded successfully\n") == GpuPriority::Absent);
	CHECK(gpuPriorityFromLog("") == GpuPriority::Absent);
	CHECK(gpuPriorityFromLog("D3D11 GPU priority setup failed (not admin?)\nD3D11 GPU priority setup success\n") ==
	      GpuPriority::Success);

	// Offered only when OBS tried and Windows refused, frames were late, and this copy is not elevated.
	CHECK(offerElevation(GpuPriority::FailedNoAdmin, true, false));
	CHECK(!offerElevation(GpuPriority::FailedNoAdmin, false, false)); // no render lag
	CHECK(!offerElevation(GpuPriority::FailedNoAdmin, true, true));   // already elevated
	CHECK(!offerElevation(GpuPriority::Success, true, false));
	CHECK(!offerElevation(GpuPriority::Absent, true, false)); // elevation would not help (Intel, OpenGL)

	// Fix round 1 (review I1, I3): what the dock shows. The button only for a split-token administrator (a UAC "yes"
	// elevates the same user); a standard account (over-the-shoulder UAC would bring back another account) gets the
	// explanation and a note without a button. Disabled while an output is busy, an update or rollback is queued (it
	// would start at this close), or Windows is still asking.
	const auto F = GpuPriority::FailedNoAdmin;
	ElevationOffer o = elevationOffer(F, true, false, true, false, false, false);
	CHECK(o.show && o.button && o.enabled && o.note.empty());
	o = elevationOffer(F, true, false, false, false, false, false);
	CHECK(o.show && !o.button && !o.enabled && o.note == kElevationNoteOtherAccount);
	o = elevationOffer(F, true, false, true, true, false, false);
	CHECK(o.show && o.button && !o.enabled && o.note == kElevationNoteBusy);
	o = elevationOffer(F, true, false, true, false, true, false);
	CHECK(o.show && o.button && !o.enabled && o.note == kElevationNoteUpdateQueued);
	o = elevationOffer(F, true, false, true, true, true, false); // busy is said first
	CHECK(!o.enabled && o.note == kElevationNoteBusy);
	o = elevationOffer(F, true, false, true, false, false, true);
	CHECK(o.button && !o.enabled && o.note.empty()); // pending: the dock shows Windows' question instead
	// Not shown at all when it would not help.
	CHECK(!elevationOffer(GpuPriority::Success, true, false, true, false, false, false).show);
	CHECK(!elevationOffer(F, false, false, true, false, false, false).show);
	CHECK(!elevationOffer(F, true, true, true, false, false, false).show);
	CHECK(!elevationOffer(GpuPriority::Absent, true, false, true, false, false, false).button);
}

int main()
{
	paths();
	versions();
	newest();
	crashModules();
	gpuPriority();
	return CHECK_RESULT();
}
