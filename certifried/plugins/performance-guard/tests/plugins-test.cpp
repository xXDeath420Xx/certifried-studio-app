// Task 3.4: the plugins view's rules (third-party = not shipped with the app, Task 4.4a; declared OBS version, modules
// the crash logs name) and the GPU priority explanation's rules (what OBS's log says, when "Restart elevated" is
// offered).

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
	CHECK(!moduleIsThirdParty(L"..\\..\\obs-plugins\\64bit\\Performance-Guard.dll", exeDir, app));
	CHECK(!moduleIsThirdParty(L"../../obs-plugins/64bit/veyra-source.dll", exeDir, app)); // Task 5.4
	CHECK(!moduleIsThirdParty(L"../../core/obs-ffmpeg/obs-ffmpeg.dll", exeDir, app));
	CHECK(!moduleIsThirdParty(app + L"\\core\\win-capture\\win-capture.dll", exeDir, app));
	CHECK(moduleIsThirdParty(L"C:/ProgramData/obs-studio/plugins/obs-ndi/bin/64bit/obs-ndi.dll", exeDir, app));
	CHECK(moduleIsThirdParty(L"../../../CertiFried Studio App2/x.dll", exeDir, app)); // ".." out of the app folder
	CHECK(moduleIsThirdParty(L"", exeDir, app));
	// Task 4.4a: inside the app folder but not shipped. A portable copy loads OBS Studio's plugins from <app>\plugins
	// (the first-run wizard copies them there), and a DLL put into <app>\obs-plugins\64bit by hand is not the app's.
	CHECK(moduleIsThirdParty(L"../../plugins/logi_obs_plugin_x64/logi_obs_plugin_x64.dll", exeDir, app));
	CHECK(moduleIsThirdParty(app + L"\\plugins\\obs-ndi\\bin\\64bit\\obs-ndi.dll", exeDir, app));
	CHECK(moduleIsThirdParty(L"../../obs-plugins/64bit/obs-ndi.dll", exeDir, app));
	CHECK(moduleIsThirdParty(L"../../obs-plugins/64bit/certifried-bridge-old.dll", exeDir, app));
	CHECK(moduleIsThirdParty(L"../../obs-plugins/certifried-bridge.dll", exeDir, app)); // not in 64bit
	CHECK(moduleIsThirdParty(L"../../bin/64bit/x.dll", exeDir, app));
	CHECK(moduleIsThirdParty(L"../../core-extra/x/x.dll", exeDir, app)); // "core" only as the whole folder name
	CHECK(moduleIsThirdParty(L"../../plugins/core/x/x.dll", exeDir, app));
	// A per-machine install, and an app folder with no trailing separator or with one.
	const std::wstring pm = L"C:\\Program Files\\CertiFried Studio App";
	CHECK(!moduleIsThirdParty(L"C:/Program Files/CertiFried Studio App/core/obs-x264/obs-x264.dll", pm + L"\\bin\\64bit",
				  pm + L"\\"));
	CHECK(moduleIsThirdParty(L"C:/ProgramData/obs-studio/plugins/x/bin/64bit/x.dll", pm + L"\\bin\\64bit", pm));
	// No app folder: nothing is the app's.
	CHECK(moduleIsThirdParty(app + L"\\core\\obs-x264\\obs-x264.dll", exeDir, L""));
	CHECK(moduleIsThirdParty(app + L"\\core\\obs-x264\\obs-x264.dll", exeDir, L"relative\\app"));
	// CI's second run: official modules came with 8.3 paths (C:\Users\RUNNER~1\...) while the app folder is long. A
	// made-up app in a new temporary folder with a long name, so the volume may give it a short one.
	{
		std::vector<wchar_t> tb(32768);
		const DWORD tn = GetTempPathW(static_cast<DWORD>(tb.size()), tb.data());
		CHECK(tn > 0 && tn < tb.size());
		const std::wstring root = std::wstring(tb.data(), tn) + L"cf-plugins-test-" +
					  std::to_wstring(GetCurrentProcessId()) + L" long folder name";
		const std::wstring module = root + L"\\core\\obs-x264\\obs-x264.dll";
		CreateDirectoryW(root.c_str(), nullptr);
		CreateDirectoryW((root + L"\\core").c_str(), nullptr);
		CreateDirectoryW((root + L"\\core\\obs-x264").c_str(), nullptr);
		HANDLE h = CreateFileW(module.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
				       nullptr);
		CHECK(h != INVALID_HANDLE_VALUE);
		if (h != INVALID_HANDLE_VALUE) {
			CloseHandle(h);
		}
		// The app gives its folder in long form (appFolder: GetLongPathNameW); %TEMP% itself may be short
		// (C:\\Users\\RUNNER~1\\... on CI), so the long form of the made-up app folder, and the module's short form.
		std::vector<wchar_t> lb(32768);
		const DWORD ln = GetLongPathNameW(root.c_str(), lb.data(), static_cast<DWORD>(lb.size()));
		const std::wstring longRoot = ln > 0 && ln < lb.size() ? std::wstring(lb.data(), ln) : root;
		std::vector<wchar_t> sb(32768);
		const DWORD sn = GetShortPathNameW(module.c_str(), sb.data(), static_cast<DWORD>(sb.size()));
		const std::wstring shortModule = sn > 0 && sn < sb.size() ? std::wstring(sb.data(), sn) : module;
		CHECK(ln > 0);
		CHECK(!moduleIsThirdParty(shortModule, longRoot + L"\\bin\\64bit", longRoot));
		CHECK(moduleIsThirdParty(shortModule, longRoot + L"\\bin\\64bit", longRoot + L"-other"));
		std::printf("8.3 case: %s\n",
			    shortModule == module ? "no short names on this volume" : "short path checked");
		DeleteFileW(module.c_str());
		RemoveDirectoryW((root + L"\\core\\obs-x264").c_str());
		RemoveDirectoryW((root + L"\\core").c_str());
		RemoveDirectoryW(root.c_str());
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
