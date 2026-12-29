// veyra-rules (Task 5.4): finding a Veyra install as Veyra lays it out (on folders made in %TEMP%), the command line and
// environment veyra-headless.exe gets (CommandLineToArgvW round trip, no VEYRA_TEST_*), the paths it must not get, its
// ready line, and when the bridge keeps it.

#include "veyra/veyra-rules.hpp"

#include "check.hpp"

#include <nlohmann/json.hpp>

#include <windows.h>
#include <shellapi.h>

#include <fstream>
#include <string>
#include <vector>

using namespace cf::veyra;
namespace fs = std::filesystem;

namespace {

void writeFile(const fs::path &p, const std::string &text)
{
	fs::create_directories(p.parent_path());
	std::ofstream(p, std::ios::binary) << text;
}

std::vector<std::wstring> argvOf(const std::wstring &cmd)
{
	std::vector<std::wstring> out;
	int n = 0;
	if (LPWSTR *a = CommandLineToArgvW(cmd.c_str(), &n)) {
		for (int i = 0; i < n; ++i) {
			out.emplace_back(a[i]);
		}
		LocalFree(a);
	}
	return out;
}

void versions()
{
	CHECK(parseCurrentVersion("2.2.2-3d842f21f325\n2.2.2-0382f5a367be\n") == std::string("2.2.2-3d842f21f325"));
	CHECK(parseCurrentVersion("2.2.5\n\n") == std::string("2.2.5"));
	CHECK(!parseCurrentVersion("2.2.5\n"));             // no previous line at all
	CHECK(!parseCurrentVersion("2.2.5\n2.2.4"));        // not newline-terminated
	CHECK(!parseCurrentVersion("2.2.5\n2.2.5\n"));      // current == previous
	CHECK(!parseCurrentVersion("../x\n\n"));
	CHECK(!parseCurrentVersion("2.2.5\r\n\r\n"));
	CHECK(!parseCurrentVersion(std::string(200, '1') + "\n\n"));
	CHECK(!parseCurrentVersion(""));
	CHECK(validVersionName("2.2.2"));
	CHECK(validVersionName("2.2.2-3d842f21f325"));
	CHECK(!validVersionName("2.2.2-3D842F21F325"));
	CHECK(!validVersionName("2.2.2-3d842f21f32"));
	CHECK(!validVersionName("02.2.2"));
	CHECK(!validVersionName("2.2"));
	CHECK(!validVersionName("65536.0.0"));
	CHECK(!validVersionName("2.2.2-"));
	CHECK(packageFlavor("VEYRA_PORTABLE_V1\nNVIDIA\n") == "NVIDIA");
	CHECK(packageFlavor("VEYRA_PORTABLE_V1\nAMD\n") == "AMD");
	CHECK(packageFlavor("VEYRA_PORTABLE_V1\nINTEL\n").empty());
	CHECK(packageFlavor("VEYRA_PORTABLE_V1\r\nNVIDIA\r\n").empty());
}

void folders()
{
	CHECK(validLocalFolder(L"C:\\Users\\a\\Apps\\Veyra\\versions\\2.2.2"));
	CHECK(validLocalFolder(L"D:/Veyra/versions/2.2.2/"));
	CHECK(!validLocalFolder(L"C:\\"));
	CHECK(!validLocalFolder(L"\\\\server\\share\\Veyra"));
	CHECK(!validLocalFolder(L"\\\\?\\C:\\Veyra"));
	CHECK(!validLocalFolder(L"C:\\Veyra\\..\\x"));
	CHECK(!validLocalFolder(L"C:\\Veyra\\.\\x"));
	CHECK(!validLocalFolder(L"C:\\Veyra.\\x"));
	CHECK(!validLocalFolder(L"C:\\Veyra \\x"));
	CHECK(!validLocalFolder(L"C:\\Veyra\\x:stream"));
	CHECK(!validLocalFolder(L"C:\\Veyra\\CON\\x"));
	CHECK(!validLocalFolder(L"C:\\Veyra\\com1.txt"));
	CHECK(!validLocalFolder(L"C:\\Ve\"yra"));
	CHECK(!validLocalFolder(L"C:\\Ve\x01yra"));
	CHECK(!validLocalFolder(L"relative\\path"));
	CHECK(!validLocalFolder(L"C:\\a\\\\b"));
	CHECK(!validLocalFolder(std::wstring(L"C:\\") + std::wstring(1100, L'a')));
}

void installs()
{
	wchar_t tmp[MAX_PATH];
	GetTempPathW(MAX_PATH, tmp);
	const fs::path base = fs::path(tmp) / (L"cf-veyra-rules-" + std::to_wstring(GetCurrentProcessId()));
	std::error_code ec;
	fs::remove_all(base, ec);
	const fs::path root = base / L"Veyra Portable";
	const std::string ver = "2.2.2-3d842f21f325";
	const fs::path vdir = root / L"versions" / ver;

	CHECK(!installAt(root)); // nothing there
	writeFile(root / L"portable-package.txt", "VEYRA_PORTABLE_V1\nNVIDIA\n");
	writeFile(root / L"current-version.txt", ver + "\n2.2.2-0382f5a367be\n");
	CHECK(!installAt(root)); // the version folder is missing
	fs::create_directories(vdir);
	auto in = installAt(root);
	CHECK(in.has_value());
	if (in) {
		CHECK(in->version == ver && in->flavor == "NVIDIA");
		CHECK(in->versionDir == vdir);
		CHECK(in->dataDir == root / L"runtime_local" / L"user-data-2.0.0");
		CHECK(!in->nvidia && !in->amd && !in->intel);
	}
	// NGX needs both the config and one of the DLLs.
	writeFile(vdir / L"runtime" / L"experimental" / L"nvngx_dlss.dll", "x");
	CHECK(!installAt(root)->nvidia);
	writeFile(vdir / L"runtime" / L"config" / L"ngx-local.json", "{}");
	CHECK(installAt(root)->nvidia);
	writeFile(vdir / L"runtime_local" / L"amd" / L"fidelityfx" / L"amd_fidelityfx_loader_dx12.dll", "x");
	writeFile(vdir / L"runtime_local" / L"intel" / L"experimental" / L"libxess_fg.dll", "x");
	in = installAt(root);
	CHECK(in && in->nvidia && in->amd && in->intel);
	// A trailing separator on the root changes nothing.
	CHECK(installAt(fs::path(root.wstring() + L"\\")).has_value());

	// No runtime\ folder: NGX from runtime_local\nvidia, its config beside it.
	const fs::path root2 = base / L"V2";
	writeFile(root2 / L"portable-package.txt", "VEYRA_PORTABLE_V1\nAMD\n");
	writeFile(root2 / L"current-version.txt", "2.2.5\n\n");
	writeFile(root2 / L"versions" / L"2.2.5" / L"runtime_local" / L"nvidia" / L"nvngx_vsr.dll", "x");
	CHECK(!installAt(root2)->nvidia);
	writeFile(root2 / L"versions" / L"2.2.5" / L"runtime_local" / L"config" / L"ngx-local.json", "{}");
	in = installAt(root2);
	CHECK(in && in->nvidia && in->flavor == "AMD");

	// Not an install: bad marker, bad state file, a file instead of a folder, an oversized state file.
	const fs::path bad = base / L"bad";
	writeFile(bad / L"portable-package.txt", "something else");
	writeFile(bad / L"current-version.txt", "2.2.5\n\n");
	fs::create_directories(bad / L"versions" / L"2.2.5");
	CHECK(!installAt(bad));
	writeFile(bad / L"portable-package.txt", "VEYRA_PORTABLE_V1\nNVIDIA\n");
	CHECK(installAt(bad).has_value());
	writeFile(bad / L"current-version.txt", "..\\..\\x\n\n");
	CHECK(!installAt(bad));
	writeFile(bad / L"current-version.txt", "2.2.5\n\n" + std::string(200, ' '));
	CHECK(!installAt(bad));
	writeFile(bad / L"current-version.txt", "2.2.6\n\n");
	writeFile(bad / L"versions" / L"2.2.6", "a file");
	CHECK(!installAt(bad));

	// Program paths.
	CHECK(rootFromProgram(root / L"Veyra.exe") == root);
	CHECK(rootFromProgram(root / L"VEYRA.EXE") == root);
	CHECK(rootFromProgram(vdir / L"veyra_qml_ui.exe") == root);
	CHECK(rootFromProgram(vdir / L"other.exe").empty());
	CHECK(rootFromProgram(root / L"x" / L"veyra_qml_ui.exe").empty());
	CHECK(rootFromProgram(L"").empty());
	CHECK(programFromCommand(L"\"C:\\Apps\\Veyra\\Veyra.exe\"") == fs::path(L"C:\\Apps\\Veyra\\Veyra.exe"));
	CHECK(programFromCommand(L"  \"C:\\Apps\\Veyra\\Veyra.exe\" --x") == fs::path(L"C:\\Apps\\Veyra\\Veyra.exe"));
	CHECK(programFromCommand(L"C:\\Apps\\Veyra\\Veyra.exe") == fs::path(L"C:\\Apps\\Veyra\\Veyra.exe"));
	CHECK(programFromCommand(L"\"unterminated").empty());
	CHECK(uninstallKeyNames().size() == 2);

	fs::remove_all(base, ec);
}

void commandLine()
{
	CHECK(quoteArg(L"abc") == L"\"abc\"");
	CHECK(quoteArg(L"C:\\a b\\") == L"\"C:\\a b\\\\\"");
	CHECK(quoteArg(L"a\"b") == L"\"a\\\"b\"");
	CHECK(quoteArg(L"a\\\"b") == L"\"a\\\\\\\"b\"");
	HeadlessArgs a;
	a.exe = L"C:\\Program Files\\CertiFried Studio App\\veyra-headless\\veyra-headless.exe";
	a.session = "0123456789abcdef";
	a.dataDir = L"C:\\Users\\a b\\Veyra\\runtime_local\\user-data-2.0.0";
	a.runtimeRoot = L"C:\\Users\\a b\\Veyra\\versions\\2.2.2-3d842f21f325\\";
	a.parentPid = 4242;
	const std::wstring cmd = headlessCommandLine(a);
	const auto argv = argvOf(cmd);
	CHECK(argv.size() == 11);
	if (argv.size() == 11) {
		CHECK(argv[0] == a.exe.wstring());
		CHECK(argv[1] == L"--session" && argv[2] == L"0123456789abcdef");
		CHECK(argv[3] == L"--control-port" && argv[4] == L"0");
		CHECK(argv[5] == L"--data-dir" && argv[6] == a.dataDir.wstring());
		CHECK(argv[7] == L"--runtime-root" && argv[8] == a.runtimeRoot.wstring());
		CHECK(argv[9] == L"--parent-pid" && argv[10] == L"4242");
	}
	// The token is never on the command line (it goes to stdin).
	CHECK(cmd.find(L"token") == std::wstring::npos);
}

void paths()
{
	const fs::path app = L"C:\\Users\\a\\AppData\\Local\\Programs\\CertiFried Studio App";
	const fs::path root = L"C:\\Users\\a\\Apps\\Veyra\\versions\\2.2.2";
	const fs::path data = L"C:\\Users\\a\\Apps\\Veyra\\runtime_local\\user-data-2.0.0";
	CHECK(pathProblem(data, root, app).empty());
	CHECK(!pathProblem(root / L"profile", root, app).empty());
	CHECK(!pathProblem(fs::path(L"C:\\USERS\\A\\Apps\\Veyra\\Versions\\2.2.2\\p"), root, app).empty());
	CHECK(!pathProblem(app / L"veyra-headless" / L"data", root, app).empty());
	CHECK(!pathProblem(data, app / L"veyra-headless", app).empty());
	CHECK(!pathProblem(L"\\\\server\\share\\p", root, app).empty());
	CHECK(!pathProblem(data, L"", app).empty());
	// Task 5.4 security ruling: no runtime root inside %TEMP%, Downloads or the scene-collection folder.
	const std::vector<fs::path> refused = {L"C:\\Users\\a\\AppData\\Local\\Temp", L"C:\\Users\\a\\Downloads\\",
					       L"C:\\Users\\a\\AppData\\Roaming\\certifried-studio-app\\basic\\scenes"};
	CHECK(pathProblem(data, root, app, refused).empty());
	CHECK(pathProblem(L"C:\\Users\\a\\AppData\\Local\\Temp\\x\\runtime_local\\user-data-2.0.0",
			  L"C:\\Users\\a\\AppData\\Local\\Temp\\x\\versions\\2.2.2", app, refused)
		      .find("temporary") != std::string::npos);
	CHECK(!pathProblem(L"C:\\Users\\a\\Downloads\\V\\runtime_local\\user-data-2.0.0",
			   L"C:\\users\\A\\downloads\\V\\versions\\2.2.2", app, refused)
		       .empty());
	CHECK(!pathProblem(data, L"C:\\Users\\a\\AppData\\Roaming\\certifried-studio-app\\basic\\scenes\\v\\versions\\1.0.0",
			   app, refused)
		       .empty());
	CHECK(pathProblem(data, L"C:\\Users\\a\\Downloads2\\versions\\2.2.2", app, refused).empty()); // a sibling
	// A sibling folder whose name starts like the app's is not inside it.
	CHECK(pathProblem(L"C:\\Users\\a\\AppData\\Local\\Programs\\CertiFried Studio App2\\p", root, app).empty());
}

void environment()
{
	const wchar_t block[] = L"=C:=C:\\x\0PATH=C:\\w\0VEYRA_TEST_ALLOW_WARP=1\0veyra_test_headless_replay=f\0"
				L"Veyra_Test_Stall_MS=5\0VEYRA_OTHER=ok\0\0";
	const std::vector<wchar_t> out = childEnvironment(block);
	std::vector<std::wstring> vars;
	for (const wchar_t *p = out.data(); *p; p += wcslen(p) + 1) {
		vars.emplace_back(p);
	}
	CHECK(vars.size() == 3);
	CHECK(vars.size() == 3 && vars[0] == L"=C:=C:\\x" && vars[1] == L"PATH=C:\\w" && vars[2] == L"VEYRA_OTHER=ok");
	CHECK(out.size() >= 2 && out[out.size() - 1] == 0 && out[out.size() - 2] == 0);
	const std::vector<wchar_t> empty = childEnvironment(nullptr);
	CHECK(empty.size() == 2 && empty[0] == 0 && empty[1] == 0);
}

void ready()
{
	ReadyLine r = parseReadyLine(R"({"ready":true,"port":51234})");
	CHECK(r.ok && r.port == 51234 && r.error.empty());
	r = parseReadyLine("{\"ready\":true,\"port\":51234}\r");
	CHECK(r.ok && r.port == 51234);
	r = parseReadyLine(R"j({"ready":false,"error":"--runtime-root needs --data-dir (the Veyra profile folder)"})j");
	CHECK(!r.ok && r.error.find("--data-dir") != std::string::npos);
	CHECK(!parseReadyLine(R"({"ready":true,"port":0})").ok);
	CHECK(!parseReadyLine(R"({"ready":true,"port":70000})").ok);
	CHECK(!parseReadyLine(R"({"ready":true,"port":"51234"})").ok);
	CHECK(!parseReadyLine(R"({"ready":"yes","port":51234})").ok);
	CHECK(!parseReadyLine("garbage").ok);
	r = parseReadyLine(R"({"ready":false,"error":")" + std::string(1000, 'e') + "\x01\"}");
	CHECK(!r.ok && r.error.size() <= 200);
	r = parseReadyLine("{\"ready\":false,\"error\":\"bad\\u0001thing\"}");
	CHECK(r.error == "bad?thing");
}

void ids()
{
	const unsigned char s[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
	CHECK(sessionFromBytes(s) == "0123456789abcdef");
	unsigned char t[32];
	for (int i = 0; i < 32; ++i) {
		t[i] = static_cast<unsigned char>(i * 7);
	}
	const std::string token = tokenFromBytes(t);
	CHECK(token.size() == 64);
	CHECK(token.find_first_not_of("0123456789abcdef") == std::string::npos);
}

void demand()
{
	Demand d;
	CHECK(!d.isWanted(Ms(0)));
	CHECK(d.idle(Ms(0)));
	d.wanted(Ms(1000));
	CHECK(d.isWanted(Ms(1000)) && d.isWanted(Ms(15999)));
	CHECK(!d.isWanted(Ms(16000)));
	CHECK(!d.idle(Ms(1000 + 5 * 60 * 1000 - 1)));
	CHECK(d.idle(Ms(1000 + 5 * 60 * 1000)));
	// Nobody sees the app and nothing goes out: it goes after 20 s, never while it is wanted.
	d.appUsed(false);
	CHECK(!d.idle(Ms(1000 + 20 * 1000 - 1)) && d.idle(Ms(1000 + 20 * 1000)));
	CHECK(Demand::kUnseenQuit > Demand::kWantedFor);
	d.appUsed(true);
	CHECK(!d.idle(Ms(1000 + 60 * 1000)));
}

void json()
{
	HostView v;
	v.state = "ready";
	v.port = 50001;
	v.session = "0123456789abcdef";
	v.token = std::string(64, 'a');
	VeyraInstall in;
	in.nvidia = true;
	v.install = in;
	auto j = nlohmann::json::parse(hostJson(v));
	CHECK(j["state"] == "ready" && j["port"] == 50001 && j["session"] == v.session && j["token"] == v.token);
	CHECK(j["install"]["found"] == true && j["install"]["nvidia"] == true && j["install"]["amd"] == false);
	// The install's paths are not part of the answer.
	CHECK(!j["install"].contains("root"));
	HostView off;
	off.state = "no_install";
	j = nlohmann::json::parse(hostJson(off));
	CHECK(j["state"] == "no_install" && j["install"]["found"] == false);
	CHECK(!j.contains("token") && !j.contains("port") && !j.contains("session"));
	// Invalid UTF-8 in a text never throws.
	HostView odd;
	odd.state = "failed";
	odd.text = "bad \xff byte";
	CHECK(!hostJson(odd).empty());
}

} // namespace

int main()
{
	versions();
	folders();
	installs();
	commandLine();
	paths();
	environment();
	ready();
	ids();
	demand();
	json();
	return CHECK_RESULT();
}
