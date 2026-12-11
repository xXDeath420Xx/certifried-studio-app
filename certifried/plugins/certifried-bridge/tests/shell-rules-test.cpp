#include "check.hpp"
#include "engine/shell-rules.hpp"

#include <cstdint>
#include <string>
#include <vector>

using cf::ProcessEntry;

int main()
{
	// Full drive paths only (pc-run.js FULL_PATH_RE): never relative, drive-relative, device or share paths.
	CHECK(cf::isFullDrivePath(L"C:\\Users\\me\\file.txt"));
	CHECK(cf::isFullDrivePath(L"d:/media"));
	CHECK(!cf::isFullDrivePath(L"C:file.txt"));
	CHECK(!cf::isFullDrivePath(L"\\Windows"));
	CHECK(!cf::isFullDrivePath(L"relative\\x"));
	CHECK(!cf::isFullDrivePath(L"\\\\server\\share\\x"));
	CHECK(!cf::isFullDrivePath(L"\\\\?\\C:\\x"));
	CHECK(!cf::isFullDrivePath(L"\\\\.\\pipe\\x"));
	CHECK(!cf::isFullDrivePath(L"1:\\x"));
	CHECK(!cf::isFullDrivePath(L""));

	// shell.open: "" = allowed, else the refusal text openPath returns.
	CHECK(cf::checkOpenTarget(L"C:\\Users\\me\\Studio\\logs").empty());
	CHECK(cf::checkOpenTarget(L"https://certifriedmultitool.com/x?y=1").empty());
	CHECK(cf::checkOpenTarget(L"HTTP://example.test/").empty());
	CHECK(!cf::checkOpenTarget(L"").empty());
	CHECK(!cf::checkOpenTarget(L"\\\\server\\share").empty());
	CHECK(!cf::checkOpenTarget(L"..\\..\\x").empty());
	CHECK(!cf::checkOpenTarget(L"file:///C:/x").empty());
	CHECK(!cf::checkOpenTarget(L"javascript:alert(1)").empty());
	CHECK(!cf::checkOpenTarget(L"ms-settings:privacy").empty());
	CHECK(!cf::checkOpenTarget(L"C:\\x\ny").empty()); // control characters
	CHECK(!cf::checkOpenTarget(std::wstring(L"C:\\x\0y", 6)).empty());

	// shell.launch: a program (.exe) by its full drive path; cwd the same way; no NUL in arguments.
	CHECK(cf::checkLaunch(L"C:\\Windows\\explorer.exe", {L"shell:AppsFolder\\A!B"}, L"").empty());
	CHECK(cf::checkLaunch(L"C:\\Program Files\\App\\App.EXE", {}, L"C:\\Program Files\\App").empty());
	CHECK(!cf::checkLaunch(L"cmd.exe", {}, L"").empty());
	CHECK(!cf::checkLaunch(L"\\\\server\\x.exe", {}, L"").empty());
	CHECK(!cf::checkLaunch(L"C:\\x\\script.bat", {}, L"").empty());
	CHECK(!cf::checkLaunch(L"C:\\x\\app.exe", {}, L"relative").empty());
	CHECK(!cf::checkLaunch(L"C:\\x\\app.exe", {}, L"\\\\server\\dir").empty());
	CHECK(!cf::checkLaunch(L"C:\\x\\app.exe", {std::wstring(L"a\0b", 3)}, L"").empty());
	CHECK(!cf::checkLaunch(L"C:\\x\\app\".exe", {}, L"").empty());

	// Command lines quote as CommandLineToArgvW reads them (and as libuv builds them).
	CHECK(cf::quoteArg(L"plain") == L"plain");
	CHECK(cf::quoteArg(L"") == L"\"\"");
	CHECK(cf::quoteArg(L"two words") == L"\"two words\"");
	CHECK(cf::quoteArg(L"say \"hi\"") == L"\"say \\\"hi\\\"\"");
	CHECK(cf::quoteArg(L"C:\\dir with space\\") == L"\"C:\\dir with space\\\\\"");
	CHECK(cf::quoteArg(L"a\\\\\"b") == L"\"a\\\\\\\\\\\"b\"");
	CHECK(cf::quoteArg(L"tab\there") == L"\"tab\there\"");
	CHECK(cf::commandLine(L"C:\\Program Files\\A\\a.exe", {L"--x", L"C:\\My Files\\v.mp4"}) ==
	      L"\"C:\\Program Files\\A\\a.exe\" --x \"C:\\My Files\\v.mp4\"");

	// openPath's error texts (engine electron-shim.js openError).
	CHECK(cf::shellOpenError(2, 0) == "The file or folder was not found");
	CHECK(cf::shellOpenError(42, 2) == "The file or folder was not found");
	CHECK(cf::shellOpenError(42, 1155) == "No program is set to open this kind of file");
	CHECK(cf::shellOpenError(31, 0) == "No program is set to open this kind of file");
	CHECK(cf::shellOpenError(42, 5) == "Access was denied");
	CHECK(cf::shellOpenError(42, 99999) == "Windows could not open it (error 99999)");
	CHECK(cf::shellOpenError(42, 0) == "Windows could not open it (error 42)");

	// Which processes to end after the engine exits: its own children, started after it, from its own folders.
	const std::uint32_t engine = 100;
	const std::uint64_t started = 5000;
	const std::vector<std::wstring> roots{L"C:\\App\\studio-engine", L"C:/Users/Me/AppData/Roaming/app/studio/"};
	std::vector<ProcessEntry> procs{
		{200, engine, 6000, L"C:\\App\\studio-engine\\app\\src\\voice\\whisper\\whisper-server.exe"}, // yes
		{201, engine, 6000, L"c:\\app\\STUDIO-ENGINE\\app\\helpers\\input-helper.exe"}, // yes, case
		{202, engine, 6000, L"\\\\?\\C:\\Users\\Me\\AppData\\Roaming\\app\\studio\\voice\\cuda\\x.exe"}, // yes
		{203, engine, 6000, L"C:\\Program Files\\Game\\game.exe"},        // a program the user opened: no
		{204, engine, 4000, L"C:\\App\\studio-engine\\app\\x.exe"},       // older than the engine: a reused pid
		{205, 999, 6000, L"C:\\App\\studio-engine\\app\\x.exe"},          // someone else's child
		{206, engine, 6000, L"C:\\App\\studio-engine-old\\x.exe"},        // a sibling folder, not inside
		{207, engine, 6000, L"C:\\App\\studio-engine\\..\\other\\x.exe"}, // climbs out
		{engine, engine, 6000, L"C:\\App\\studio-engine\\node.exe"},      // the engine itself
		{208, engine, 6000, L""},                                         // no image path known
		{0, engine, 6000, L"C:\\App\\studio-engine\\x.exe"},
	};
	const auto end = cf::engineHelpersToEnd(procs, engine, started, roots);
	CHECK((end == std::vector<std::uint32_t>{200, 201, 202}));
	CHECK(cf::engineHelpersToEnd(procs, engine, started, {}).empty());
	CHECK(cf::engineHelpersToEnd(procs, 0, started, roots).empty());

	return CHECK_RESULT();
}
