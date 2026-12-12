#include "check.hpp"
#include "services/service-rules.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

using json = nlohmann::json;

namespace {

// Malformed payloads every parser must refuse without throwing.
const std::vector<json> &junk()
{
	static const std::vector<json> j{nullptr, 1, "x", json::array(), true, json::object()};
	return j;
}

std::string cps(std::size_t n, const char *unit)
{
	std::string s;
	for (std::size_t i = 0; i < n; ++i) {
		s += unit;
	}
	return s;
}

} // namespace

int main()
{
	using namespace cf;

	// ── dialog.open ──
	{
		OpenDialogRequest r;
		CHECK(parseOpenDialog(
			      json{{"title", "Pick a folder Studio may use"}, {"properties", {"openDirectory"}}}, r) ==
		      "");
		CHECK(r.directory && !r.multi && r.title == "Pick a folder Studio may use" && r.nameFilters.empty());

		r = {};
		CHECK(parseOpenDialog(json{{"title", "Pick a program"},
					   {"properties", {"openFile"}},
					   {"filters", {{{"name", "Programs"}, {"extensions", {"exe", "bat", "cmd"}}}}}},
				      r) == "");
		CHECK(!r.directory && !r.multi);
		CHECK(r.nameFilters.size() == 1 && r.nameFilters[0] == "Programs (*.exe *.bat *.cmd)");

		r = {};
		CHECK(parseOpenDialog(json{{"properties", {"openFile", "multiSelections"}},
					   {"filters",
					    {{{"name", "Images"}, {"extensions", {"png", "JPG"}}},
					     {{"name", "All Files"}, {"extensions", {"*"}}}}},
					   {"defaultPath", "C:\\Users\\me\\Pictures"},
					   {"buttonLabel", "Use"}},
				      r) == "");
		CHECK(r.multi && r.nameFilters.size() == 2 && r.nameFilters[0] == "Images (*.png *.JPG)" &&
		      r.nameFilters[1] == "All Files (*)");
		CHECK(r.defaultPath == "C:\\Users\\me\\Pictures" && r.buttonLabel == "Use");

		// Nothing given: one file, no filters (Electron's default).
		r = {};
		CHECK(parseOpenDialog(json::object(), r) == "" && !r.directory && !r.multi);
		// null fields are the same as missing ones.
		CHECK(parseOpenDialog(json{{"title", nullptr}, {"filters", nullptr}, {"properties", nullptr}}, r) ==
		      "");
		// openDirectory wins over openFile (Windows cannot pick both at once); multi applies to files only.
		r = {};
		CHECK(parseOpenDialog(json{{"properties", {"openFile", "openDirectory", "multiSelections"}}}, r) == "");
		CHECK(r.directory && !r.multi);
		// Other Electron properties are ignored.
		CHECK(parseOpenDialog(json{{"properties", {"showHiddenFiles", "dontAddToRecent"}}}, r) == "");

		for (const json &bad : {
			     json(nullptr),
			     json(1),
			     json::array(),
			     json{{"properties", "openDirectory"}},
			     json{{"properties", {1}}},
			     json{{"title", 5}},
			     json{{"title", "a\nb"}},
			     json{{"title", std::string(201, 'a')}},
			     json{{"buttonLabel", std::string(61, 'a')}},
			     json{{"defaultPath", "relative\\path"}},
			     json{{"defaultPath", "\\\\server\\share"}},
			     json{{"filters", "x"}},
			     json{{"filters", {1}}},
			     json{{"filters", {{{"name", "P"}}}}},
			     json{{"filters", {{{"name", "P"}, {"extensions", "exe"}}}}},
			     json{{"filters", {{{"name", "P"}, {"extensions", json::array()}}}}},
			     json{{"filters", {{{"name", "P (x)"}, {"extensions", {"exe"}}}}}},
			     json{{"filters", {{{"name", ""}, {"extensions", {"exe"}}}}}},
			     json{{"filters", {{{"name", "P"}, {"extensions", {"e xe"}}}}}},
			     json{{"filters", {{{"name", "P"}, {"extensions", {"*.exe"}}}}}},
			     json{{"filters", {{{"name", "P"}, {"extensions", {"exe;rm"}}}}}},
			     json{{"filters", {{{"name", "P"}, {"extensions", {std::string(17, 'e')}}}}}},
		     }) {
			OpenDialogRequest x;
			CHECK(parseOpenDialog(bad, x) != "");
		}
		json many = json::array();
		for (int i = 0; i < 21; ++i) {
			many.push_back({{"name", "F"}, {"extensions", {"a"}}});
		}
		CHECK(parseOpenDialog(json{{"filters", many}}, r) != "");
	}

	// ── prompt.show ──
	{
		PromptRequest p;
		CHECK(parsePromptShow(json{{"promptId", "p3"},
					   {"kind", "yesno"},
					   {"title", "Raid?"},
					   {"message", "Raid them back?"},
					   {"choices", json::array()},
					   {"timeoutMs", 45000},
					   {"theme", "sand"}},
				      p) == "");
		CHECK(p.promptId == "p3" && p.kind == "yesno" && p.title == "Raid?" && p.message == "Raid them back?" &&
		      p.choices.empty() && p.timeoutMs == 45000 && p.theme == "sand");

		p = {};
		CHECK(parsePromptShow(json{{"promptId", "p4"},
					   {"kind", "choice"},
					   {"title", ""},
					   {"message", "Which one?"},
					   {"choices", {"Red", "Blue", "Green"}},
					   {"timeoutMs", 30000},
					   {"theme", "light"}},
				      p) == "");
		CHECK(p.kind == "choice" && p.choices.size() == 3 && p.choices[2] == "Green" &&
		      p.title == "CertiFried Studio");

		// A choice with a tab or newline (prompts.js keeps them): shown with spaces, answered with Studio's own text
		// (main.js checks the answer against its choices).
		p = {};
		CHECK(parsePromptShow(json{{"promptId", "c"},
					   {"kind", "choice"},
					   {"message", "m"},
					   {"choices", {"a\tb", "c\nd"}}},
				      p) == "");
		CHECK(p.choices.size() == 2 && p.choices[0] == "a\tb" && p.choices[1] == "c\nd");
		CHECK(p.choiceLabels.size() == 2 && p.choiceLabels[0] == "a b" && p.choiceLabels[1] == "c d");

		// Defaults: unknown kind -> yesno, unknown theme -> dark, missing timeout -> 30 s; clamps.
		p = {};
		CHECK(parsePromptShow(json{{"promptId", "a"}, {"kind", "weird"}, {"message", "m"}, {"theme", "neon"}},
				      p) == "");
		CHECK(p.kind == "yesno" && p.theme == "dark" && p.timeoutMs == 30000 && p.title == "CertiFried Studio");
		CHECK(parsePromptShow(json{{"promptId", "a"}, {"message", "m"}, {"timeoutMs", 5}}, p) == "" &&
		      p.timeoutMs == kPromptMinMs);
		CHECK(parsePromptShow(json{{"promptId", "a"}, {"message", "m"}, {"timeoutMs", 1e12}}, p) == "" &&
		      p.timeoutMs == kPromptMaxMs);
		CHECK(parsePromptShow(json{{"promptId", "a"}, {"message", "m"}, {"timeoutMs", "60000"}}, p) == "" &&
		      p.timeoutMs == 30000);
		CHECK(parsePromptShow(json{{"promptId", "a"}, {"message", "m"}, {"timeoutMs", -1}}, p) == "" &&
		      p.timeoutMs == kPromptMinMs);
		// text: no choices needed; choices given for text are ignored.
		CHECK(parsePromptShow(json{{"promptId", "a"}, {"kind", "text"}, {"message", "m"}, {"choices", {"x"}}},
				      p) == "" &&
		      p.kind == "text" && p.choices.empty());
		// Control characters: spaces (title), newlines kept in the message; caps in code points (é is 2 bytes).
		CHECK(parsePromptShow(json{{"promptId", "a"},
					   {"title", "a\tb\x01"
						     "c"},
					   {"message", "line1\nline2\x7f!"},
					   {"theme", "dark"}},
				      p) == "");
		CHECK(p.title == "a b c" && p.message == "line1\nline2 !");
		CHECK(parsePromptShow(json{{"promptId", "a"},
					   {"title", cps(90, "\xC3\xA9")},
					   {"message", cps(600, "\xC3\xA9")}},
				      p) == "");
		CHECK(p.title == cps(80, "\xC3\xA9") && p.message == cps(500, "\xC3\xA9"));

		for (const json &bad : {
			     json(nullptr),
			     json::array(),
			     json{{"message", "m"}},                                     // no id
			     json{{"promptId", ""}, {"message", "m"}},                   // empty id
			     json{{"promptId", "a b"}, {"message", "m"}},                // bad id
			     json{{"promptId", std::string(65, 'a')}, {"message", "m"}}, // long id
			     json{{"promptId", 3}, {"message", "m"}},
			     json{{"promptId", "a"}},                     // no message
			     json{{"promptId", "a"}, {"message", 5}},     // message not text
			     json{{"promptId", "a"}, {"message", "   "}}, // blank message
			     json{{"promptId", "a"}, {"message", "m"}, {"title", 5}},
			     json{{"promptId", "a"}, {"message", "m"}, {"kind", "choice"}, {"choices", {"one"}}},
			     json{{"promptId", "a"}, {"message", "m"}, {"kind", "choice"}, {"choices", "a|b"}},
			     json{{"promptId", "a"}, {"message", "m"}, {"kind", "choice"}, {"choices", {"a", 2}}},
			     json{{"promptId", "a"}, {"message", "m"}, {"kind", "choice"}, {"choices", {"a", ""}}},
			     json{{"promptId", "a"},
				  {"message", "m"},
				  {"kind", "choice"},
				  {"choices", {"1", "2", "3", "4", "5", "6", "7"}}},
			     json{{"promptId", "a"},
				  {"message", "m"},
				  {"kind", "choice"},
				  {"choices", {"a", std::string(61, 'x')}}},
		     }) {
			PromptRequest x;
			CHECK(parsePromptShow(bad, x) != "");
		}

		std::string id;
		CHECK(parsePromptClose(json{{"promptId", "p12"}}, id) == "" && id == "p12");
		for (const json &bad : junk()) {
			std::string x;
			CHECK(parsePromptClose(bad, x) != "");
		}
		CHECK(parsePromptClose(json{{"promptId", "a/b"}}, id) != "");

		CHECK(promptAnswer(nullptr) == json({{"value", nullptr}}));
		const std::string yes = "yes";
		CHECK(promptAnswer(&yes) == json({{"value", "yes"}}));
		const std::string longText = cps(250, "\xC3\xA9");
		CHECK(promptAnswer(&longText) == json({{"value", cps(200, "\xC3\xA9")}}));
	}

	// ── clipboard.write ──
	{
		std::string t;
		CHECK(parseClipboardWrite(json{{"text", "hello"}}, t) == "" && t == "hello");
		CHECK(parseClipboardWrite(json{{"text", ""}}, t) == "" && t.empty());
		for (const json &bad : junk()) {
			CHECK(parseClipboardWrite(bad, t) != "");
		}
		CHECK(parseClipboardWrite(json{{"text", 5}}, t) != "");
		CHECK(parseClipboardWrite(json{{"text", std::string(1024 * 1024 + 1, 'a')}}, t) != "");
	}

	// ── shell.readShortcut ──
	{
		std::string p;
		CHECK(parseShortcutPath(
			      json{{"path", "C:\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs\\App.lnk"}},
			      p) == "");
		CHECK(p == "C:\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs\\App.lnk");
		CHECK(parseShortcutPath(json{{"path", "d:/x/Y.LNK"}}, p) == "");
		for (const json &bad : junk()) {
			CHECK(parseShortcutPath(bad, p) != "");
		}
		for (const char *bad : {"", "App.lnk", "\\\\server\\share\\a.lnk", "\\\\?\\C:\\a.lnk", "C:a.lnk",
					"C:\\a.exe", "C:\\a.lnk.txt", "C:\\a\"b.lnk", "C:\\a\nb.lnk", "C:\\a.lnk\\"}) {
			CHECK(parseShortcutPath(json{{"path", bad}}, p) != "");
		}
		CHECK(parseShortcutPath(json{{"path", "C:\\" + std::string(32800, 'a') + ".lnk"}}, p) != "");
	}

	// ── hotkey.register / unregister ──
	{
		std::string id;
		ParsedAccelerator acc;
		CHECK(parseHotkeyRegister(json{{"id", "k1"}, {"accelerator", "Ctrl+Shift+F1"}}, id, acc) == "");
		CHECK(id == "k1" && acc.ok && acc.mods == (kModControl | kModShift) && acc.vk == 0x70);
		CHECK(parseHotkeyRegister(json{{"id", "k1"}, {"accelerator", "Ctrl+Nope"}}, id, acc) != "");
		CHECK(parseHotkeyRegister(json{{"id", "k 1"}, {"accelerator", "F13"}}, id, acc) != "");
		CHECK(parseHotkeyRegister(json{{"id", 1}, {"accelerator", "F13"}}, id, acc) != "");
		CHECK(parseHotkeyRegister(json{{"id", "k1"}, {"accelerator", 5}}, id, acc) != "");
		for (const json &bad : junk()) {
			CHECK(parseHotkeyRegister(bad, id, acc) != "");
			CHECK(parseHotkeyId(bad, id) != "");
		}
		CHECK(parseHotkeyId(json{{"id", "k7"}}, id) == "" && id == "k7");
		CHECK(parseHotkeyId(json{{"id", std::string(65, 'k')}}, id) != "");
	}

	// ── app.setLoginItem ──
	{
		bool open = false;
		CHECK(parseLoginItem(json{{"openAtLogin", true}}, open) == "" && open);
		CHECK(parseLoginItem(json{{"openAtLogin", false}}, open) == "" && !open);
		CHECK(parseLoginItem(json{{"open", true}}, open) == "" && open);
		CHECK(parseLoginItem(json{{"openAtLogin", "yes"}}, open) != "");
		for (const json &bad : junk()) {
			CHECK(parseLoginItem(bad, open) != "");
		}
		CHECK(std::string(kLoginItemName) == "CertiFriedStudioApp");
		CHECK(loginCommand(
			      "C:\\Users\\me\\AppData\\Local\\Programs\\CertiFried Studio App\\bin\\64bit\\certifried-studio.exe") ==
		      "\"C:\\Users\\me\\AppData\\Local\\Programs\\CertiFried Studio App\\bin\\64bit\\certifried-studio.exe\" "
		      "--minimize-to-tray");
	}

	// ── certifried-studio:// links ──
	{
		// Per user and logon session (the scope of OBS's single-instance mutex); D02's cf_link_pipe_name builds the same.
		CHECK(linkPipeName("S-1-5-21-1-2-3-1001", 2) ==
		      "\\\\.\\pipe\\certifried-studio-app-link-S-1-5-21-1-2-3-1001-2");
		CHECK(linkPipeName("S-1-5-21-9", 0) == "\\\\.\\pipe\\certifried-studio-app-link-S-1-5-21-9-0");
		CHECK(linkPipeName("", 1).empty());
		CHECK(linkPipeName("S-1-5-21-9\\..\\x", 1).empty()); // only a SID's characters
		CHECK(isStudioLink("certifried-studio://pair?code=ABCD-1234"));
		CHECK(isStudioLink("CERTIFRIED-STUDIO://pair?code=x"));
		CHECK(isStudioLink("certifried-studio://" + std::string(kMaxLinkBytes - 20, 'a')));
		CHECK(!isStudioLink("certifried-studio://" + std::string(kMaxLinkBytes - 19, 'a')));
		for (const char *bad :
		     {"", "certifried-studio:", "certifried-studio://", "certifried-studio:pair?code=1",
		      "https://certifriedmultitool.com", "certifried-studiox://a", " certifried-studio://a",
		      "certifried-studio://a b", "certifried-studio://a\"b", "certifried-studio://a\tb",
		      "certifried-studio://a\x7f", "certifried-studio://a\nb",
		      // Printable ASCII only: the narrow (best-fit ANSI) argv must read exactly the same text.
		      "certifried-studio://x\xE2\x80\x82--verbose", // U+2002 EN SPACE
		      "certifried-studio://x\xE3\x80\x80y",         // U+3000 IDEOGRAPHIC SPACE
		      "certifried-studio://\xC3\xA9",               // é
		      "certifried-studio://x\xEF\xBC\x82y"}) {      // U+FF02 FULLWIDTH QUOTATION MARK
			CHECK(!isStudioLink(bad));
		}
		CHECK(!isStudioLink(std::string("certifried-studio://a\0b", 23)));

		const std::string exe =
			"C:\\Users\\me\\AppData\\Local\\Programs\\CertiFried Studio App\\bin\\64bit\\certifried-studio.exe";
		const std::string ours = linkCommand(exe);
		CHECK(ours == "\"" + exe + "\" --cf-link \"%1\"");
		CHECK(commandExe(ours) == exe);
		CHECK(commandExe(
			      "\"C:\\Users\\me\\AppData\\Local\\Programs\\CertiFried Studio\\CertiFried Studio.exe\" \"%1\"") ==
		      "C:\\Users\\me\\AppData\\Local\\Programs\\CertiFried Studio\\CertiFried Studio.exe");
		CHECK(commandExe("C:\\x\\app.exe %1") == "C:\\x\\app.exe");
		CHECK(commandExe("  \"C:\\x y\\a.exe\"") == "C:\\x y\\a.exe");
		CHECK(commandExe("") == "" && commandExe("\"unterminated") == "");

		CHECK(isElectronStudioExe(
			"C:\\Users\\me\\AppData\\Local\\Programs\\CertiFried Studio\\CertiFried Studio.exe"));
		CHECK(isElectronStudioExe("D:/apps/certifried studio.EXE"));
		CHECK(!isElectronStudioExe(exe));
		CHECK(!isElectronStudioExe("C:\\x\\NotCertiFried Studio.exe"));
		CHECK(!isElectronStudioExe(""));

		const std::string electron =
			"\"C:\\Users\\me\\AppData\\Local\\Programs\\CertiFried Studio\\CertiFried Studio.exe\" \"%1\"";
		// Not installed, not ours yet: write. Already ours (any case): leave. Installed: leave. Portable: leave.
		CHECK(shouldRegisterLinksAtStart("", ours, false, false));
		CHECK(shouldRegisterLinksAtStart(electron, ours, false,
						 false)); // a leftover from an uninstalled Studio
		CHECK(!shouldRegisterLinksAtStart(ours, ours, false, false));
		CHECK(!shouldRegisterLinksAtStart(ours.substr(0, 4) + "USERS" + ours.substr(9), ours, false, false));
		CHECK(!shouldRegisterLinksAtStart(electron, ours, true, false));
		CHECK(!shouldRegisterLinksAtStart("", ours, true, false));
		CHECK(!shouldRegisterLinksAtStart("", ours, false, true));

		CHECK(argvLink({exe, "--cf-link", "certifried-studio://pair?code=1"}) ==
		      "certifried-studio://pair?code=1");
		CHECK(argvLink({exe}) == "");
		CHECK(argvLink({exe, "--cf-link"}) == "");
		CHECK(argvLink({exe, "--cf-link", "https://x"}) == "");
		CHECK(argvLink({exe, "--multi", "--cf-link", "certifried-studio://a"}) == "");
		CHECK(argvLink({exe, "--cf-link", "certifried-studio://a", "--startstreaming"}) == "");
	}

	return CHECK_RESULT();
}
