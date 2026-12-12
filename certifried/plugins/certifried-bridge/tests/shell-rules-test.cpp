#include "check.hpp"
#include "engine/shell-rules.hpp"

#include <algorithm>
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
	// R29: plain network paths, as Electron Studio opened them (a network folder of the H9 folder list)
	CHECK(cf::checkOpenTarget(L"\\\\server\\share").empty());
	CHECK(cf::checkOpenTarget(L"\\\\nas\\Stream Clips\\2026").empty());
	CHECK(!cf::checkOpenTarget(L"\\\\?\\C:\\x").empty()); // device paths
	CHECK(!cf::checkOpenTarget(L"\\\\.\\pipe\\x").empty());
	CHECK(!cf::checkOpenTarget(L"\\\\?\\UNC\\server\\share").empty());
	CHECK(!cf::checkOpenTarget(L"\\\\\\server\\share").empty()); // a third backslash
	CHECK(!cf::checkOpenTarget(L"\\\\server").empty());          // no share
	CHECK(!cf::checkOpenTarget(L"\\\\server\\").empty());
	CHECK(!cf::checkOpenTarget(L"\\\\\\share").empty());                     // no server
	CHECK(!cf::checkOpenTarget(L"\\\\server\\share\\x.txt:hidden").empty()); // ':' after the share
	CHECK(!cf::checkOpenTarget(L"\\\\srv:445\\share").empty());
	CHECK(!cf::checkOpenTarget(L"\\\\server\\share\\\"x").empty());
	CHECK(!cf::checkOpenTarget(L"\\\\server\\share\\x\ny").empty());
	CHECK(!cf::checkOpenTarget(L"//server/share").empty());
	CHECK(cf::isNetworkPath(L"\\\\server\\share\\app.exe", true));
	CHECK(!cf::isNetworkPath(L"\\\\server\\share", true));
	CHECK(!cf::isNetworkPath(L"\\\\server\\share\\", true));
	CHECK(!cf::checkOpenTarget(L"..\\..\\x").empty());
	CHECK(!cf::checkOpenTarget(L"file:///C:/x").empty());
	CHECK(!cf::checkOpenTarget(L"javascript:alert(1)").empty());
	CHECK(!cf::checkOpenTarget(L"ms-settings:privacy").empty());
	CHECK(!cf::checkOpenTarget(L"C:\\x\ny").empty()); // control characters
	CHECK(!cf::checkOpenTarget(std::wstring(L"C:\\x\0y", 6)).empty());
	// A URL with a quote, whitespace or a control character is refused (it could split into more than one argument
	// for the program that opens it); paths keep their spaces but never hold a quote.
	CHECK(!cf::checkOpenTarget(L"https://example.test/a b").empty());
	CHECK(!cf::checkOpenTarget(L"https://example.test/\"--x").empty());
	CHECK(!cf::checkOpenTarget(L"https://example.test/\tx").empty());
	CHECK(!cf::checkOpenTarget(L"https://example.test/\u3000x").empty()); // ideographic space
	CHECK(!cf::checkOpenTarget(L"https://example.test/\x85x").empty());   // next line
	CHECK(!cf::checkOpenTarget(L"https://example.test/x\x7f").empty());
	CHECK(cf::checkOpenTarget(L"https://example.test/a%20b?q=1&r=2#f").empty());
	CHECK(cf::checkOpenTarget(L"C:\\My Files\\video one.mp4").empty());
	CHECK(!cf::checkOpenTarget(L"C:\\My Files\\\"x").empty());

	// shell.launch: a program (.exe) by its full drive path; cwd the same way; no NUL in arguments.
	CHECK(cf::checkLaunch(L"C:\\Windows\\explorer.exe", {L"shell:AppsFolder\\A!B"}, L"").empty());
	CHECK(cf::checkLaunch(L"C:\\Program Files\\App\\App.EXE", {}, L"C:\\Program Files\\App").empty());
	CHECK(!cf::checkLaunch(L"cmd.exe", {}, L"").empty());
	CHECK(!cf::checkLaunch(L"\\\\server\\x.exe", {}, L"").empty()); // a share named x.exe, no program in it
	CHECK(cf::checkLaunch(L"\\\\server\\tools\\app.exe", {}, L"\\\\server\\tools").empty()); // R29: on a share
	CHECK(!cf::checkLaunch(L"\\\\?\\C:\\x\\app.exe", {}, L"").empty());
	CHECK(!cf::checkLaunch(L"\\\\server\\tools\\cmd.exe", {}, L"").empty()); // still no shells
	CHECK(!cf::checkLaunch(L"C:\\x\\script.bat", {}, L"").empty());
	CHECK(!cf::checkLaunch(L"C:\\x\\app.exe", {}, L"relative").empty());
	CHECK(cf::checkLaunch(L"C:\\x\\app.exe", {}, L"\\\\server\\dir").empty());
	CHECK(!cf::checkLaunch(L"C:\\x\\app.exe", {}, L"\\\\.\\dir").empty());
	CHECK(!cf::checkLaunch(L"C:\\x\\app.exe", {std::wstring(L"a\0b", 3)}, L"").empty());
	CHECK(!cf::checkLaunch(L"C:\\x\\app\".exe", {}, L"").empty());
	// Programs that re-read their command line as script are never started (cmd.exe /c, PowerShell): an argument would
	// become code. Any folder, any case, and whatever %ComSpec% names.
	CHECK(!cf::checkLaunch(L"C:\\Windows\\System32\\cmd.exe", {L"/d", L"/c", L"C:\\x.bat"}, L"").empty());
	CHECK(!cf::checkLaunch(L"C:\\WINDOWS\\system32\\CMD.EXE", {}, L"").empty());
	CHECK(!cf::checkLaunch(L"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe", {}, L"").empty());
	CHECK(!cf::checkLaunch(L"C:\\Program Files\\PowerShell\\7\\pwsh.exe", {}, L"").empty());
	CHECK(!cf::checkLaunch(L"D:/tools/Cmd.exe", {}, L"").empty());
	CHECK(!cf::checkLaunch(L"C:\\Tools\\tcc.exe", {}, L"", L"c:\\tools\\TCC.EXE").empty()); // %ComSpec%
	CHECK(cf::checkLaunch(L"C:\\Tools\\tcc.exe", {}, L"", L"C:\\Windows\\System32\\cmd.exe").empty());
	CHECK(cf::checkLaunch(L"C:\\x\\notcmd.exe", {}, L"").empty());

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

	// shell.runScript (Task 2.10b): a batch file (.bat, .cmd) by its full drive path; no %, quote or control character in
	// the path or any argument (cmd expands %VAR% even inside quotes; a quote would end the quoted part).
	CHECK(cf::checkRunScript(L"C:\\Tools\\scene.bat", {L"one", L"two words", L"a&b|c>d<e^f(g)h!i"}, L"C:\\Tools")
		      .empty());
	CHECK(cf::checkRunScript(L"D:/My Scripts/Go Live.CMD", {}, L"").empty());
	CHECK(cf::checkRunScript(L"C:\\a&b (x)\\run.bat", {L""}, L"").empty()); // metacharacters stay inside quotes
	CHECK(!cf::checkRunScript(L"C:\\Tools\\app.exe", {}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\Tools\\script.ps1", {}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\Tools\\scene.bat.txt", {}, L"").empty());
	CHECK(!cf::checkRunScript(L"scene.bat", {}, L"").empty());
	CHECK(!cf::checkRunScript(L"\\\\server\\share\\scene.bat", {}, L"").empty());
	CHECK(!cf::checkRunScript(L"\\\\?\\C:\\scene.bat", {}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\100%\\scene.bat", {}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\x\"\\scene.bat", {}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\x\\notes.txt:hidden.bat", {}, L"").empty()); // an alternate data stream
	CHECK(!cf::checkRunScript(L"C:\\x\n\\scene.bat", {}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\Tools\\scene.bat", {L"%PATH%"}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\Tools\\scene.bat", {L"50%"}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\Tools\\scene.bat", {L"a\"&calc&\""}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\Tools\\scene.bat", {L"a\r\ncalc"}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\Tools\\scene.bat", {L"a\ncalc"}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\Tools\\scene.bat", {std::wstring(L"a\0b", 3)}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\Tools\\scene.bat", {L"tab\there"}, L"").empty());
	CHECK(!cf::checkRunScript(L"C:\\Tools\\scene.bat", {L"x\x85y"}, L"").empty()); // C1 control
	CHECK(!cf::checkRunScript(L"C:\\Tools\\scene.bat", {}, L"Tools").empty());
	CHECK(!cf::checkRunScript(L"C:\\Tools\\scene.bat", {}, L"\\\\server\\x").empty());

	// Which arguments are quoted: empty, or anything outside [A-Za-z0-9._-+:/\\@#$*~].
	CHECK(!cf::needsCmdQuotes(L"live"));
	CHECK(!cf::needsCmdQuotes(L"C:\\Clips\\a-1_b.mp4"));
	CHECK(cf::needsCmdQuotes(L"--scene=x")); // '=' splits cmd's batch arguments
	CHECK(!cf::needsCmdQuotes(L"https://x.test/a#b"));
	CHECK(!cf::needsCmdQuotes(L"C:\\dir\\"));
	for (const wchar_t *q : {L"", L"a b", L"a,b", L"a;b", L"a=b", L"a&b", L"a|b", L"a<b", L"a>b", L"a^b", L"(a)",
				 L"a!b", L"\u00e9", L"a\tb"}) {
		CHECK(cf::needsCmdQuotes(q));
	}

	// The command line for cmd.exe: /d (no AutoRun), /v:off (no !VAR!), /s /c with the whole command in one more pair of
	// quotes that /s strips; the script quoted, an argument only when needed, so & | < > ^ ( ) stay text. In a quoted
	// argument, backslashes before the closing quote are doubled (a program the script hands "%1" to reads them back).
	const std::wstring cmd = L"C:\\Windows\\system32\\cmd.exe";
	CHECK(cf::scriptCommandLine(cmd, L"C:\\Tools\\scene.bat", {}) ==
	      L"C:\\Windows\\system32\\cmd.exe /d /v:off /s /c \"\"C:\\Tools\\scene.bat\"\"");
	CHECK(cf::scriptCommandLine(cmd, L"C:\\a&b\\x.cmd",
				    {L"one", L"two words", L"a&calc", L"", L"C:\\dir\\", L"C:\\my dir\\"}) ==
	      L"C:\\Windows\\system32\\cmd.exe /d /v:off /s /c \"\"C:\\a&b\\x.cmd\" one \"two words\" \"a&calc\" \"\" "
	      L"C:\\dir\\ \"C:\\my dir\\\\\"\"");
	CHECK(cf::scriptCommandLine(L"C:\\Win Dows\\cmd.exe", L"C:\\x.bat", {L"^|<>()!"}) ==
	      L"\"C:\\Win Dows\\cmd.exe\" /d /v:off /s /c \"\"C:\\x.bat\" \"^|<>()!\"\"");
	// Every quote on the line comes in pairs: after each argument cmd is outside quotes again, so no argument can end
	// another's quoted part (arguments holding a quote are refused above).
	{
		const std::wstring line = cf::scriptCommandLine(cmd, L"C:\\x.bat", {L"a b", L"c&d", L"e\\"});
		CHECK(std::count(line.begin(), line.end(), L'"') % 2 == 0);
	}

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
	const std::uint64_t exited = 9000;
	const auto end = cf::engineHelpersToEnd(procs, engine, started, exited, roots);
	CHECK((end == std::vector<std::uint32_t>{200, 201, 202}));
	CHECK(cf::engineHelpersToEnd(procs, engine, started, exited, {}).empty());
	CHECK(cf::engineHelpersToEnd(procs, 0, started, exited, roots).empty());

	// The time window: a child counts only when it was created while the engine ran (after its start, before its
	// exit). One created at or after the exit has a reused parent pid; an unknown exit time chooses nothing.
	{
		const std::wstring img = L"C:\\App\\studio-engine\\h.exe";
		const std::vector<ProcessEntry> w{{301, engine, started, img},       // at the start: no
						  {302, engine, started + 1, img},   // just after: yes
						  {303, engine, exited - 1, img},    // just before the exit: yes
						  {304, engine, exited, img},        // at the exit: no
						  {305, engine, exited + 500, img}}; // after: no (pid reused)
		CHECK((cf::engineHelpersToEnd(w, engine, started, exited, roots) ==
		       std::vector<std::uint32_t>{302, 303}));
		CHECK(cf::engineHelpersToEnd(w, engine, started, 0, roots).empty());
		CHECK(cf::engineHelpersToEnd(w, engine, exited, started, roots).empty()); // a window that makes no sense
	}

	return CHECK_RESULT();
}
