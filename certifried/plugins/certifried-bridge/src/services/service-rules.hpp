#pragma once

// Pure rules for the bridge's native services (Task 2.8): the type-checked shapes of studio-engine's requests, and the
// command lines and link checks for the login item and certifried-studio:// links. No libobs, no Qt, no Windows
// headers: unit tested in tests/service-rules-test.cpp. Every parse* returns "" on success, else the reason (answered
// as error 'bad_params'); none of them throws, whatever the engine sends.
//
//   dialog.open {properties?, filters?, title?, defaultPath?, buttonLabel?}  (Electron's showOpenDialog options)
//   prompt.show {promptId, kind, title, message, choices, timeoutMs, theme}   (main.js showPromptWindow's question)
//   prompt.close {promptId}
//   clipboard.write {text}
//   shell.readShortcut {path}
//   hotkey.register {id, accelerator}, hotkey.unregister {id}
//   app.setLoginItem {openAtLogin} (also {open})

#include "services/accelerator.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <string>
#include <vector>

namespace cf {

// ── dialog.open ──
struct OpenDialogRequest {
	bool directory = false;  // properties has 'openDirectory'
	bool multi = false;      // properties has 'multiSelections' (files only)
	std::string title;       // ≤ 200 bytes, no control characters ("" = Windows' own)
	std::string defaultPath; // a full drive path, or ""
	std::string buttonLabel; // ≤ 60 bytes, no control characters
	// Qt name filters, e.g. "Programs (*.exe *.bat *.cmd)", in the order given; "All files (*)" for extension '*'.
	std::vector<std::string> nameFilters;
};
std::string parseOpenDialog(const nlohmann::json &params, OpenDialogRequest &out);

// ── prompt.show / prompt.close ──
inline constexpr int kPromptMinMs = 1000;
inline constexpr int kPromptMaxMs = 10 * 60 * 1000;

struct PromptRequest {
	std::string promptId;             // [A-Za-z0-9_-]{1,64}
	std::string kind;                 // "yesno" | "text" | "choice" (anything else: "yesno", as prompts.js)
	std::string title;                // ≤ 80 code points, control characters as spaces; "" -> "CertiFried Studio"
	std::string message;              // ≤ 500 code points, control characters other than \n as spaces
	std::vector<std::string> choices; // choice only: 2-6, each 1-60 code points, as Studio sent them (the answer)
	std::vector<std::string> choiceLabels; // the same, control characters (tab, newline) as spaces (what is shown)
	int timeoutMs = 30000;                 // clamped to [kPromptMinMs, kPromptMaxMs]; missing/not a number: 30000
	std::string theme;                     // "dark" | "light" | "sand" (anything else: "dark", as prompt.js)
};
std::string parsePromptShow(const nlohmann::json &params, PromptRequest &out);
std::string parsePromptClose(const nlohmann::json &params, std::string &promptId);

// What the person's choice sends back (main.js prompt:answer): null (Skip, Esc, closed, timed out) or the text,
// cut to 200 code points. The reply is {value: <string|null>}.
nlohmann::json promptAnswer(const std::string *value);

// ── clipboard.write ──
// The text itself; the caller cuts it to 2000 UTF-16 units (QString::left, as main.js app:copy). Over 1 MiB is
// refused.
std::string parseClipboardWrite(const nlohmann::json &params, std::string &text);

// ── shell.readShortcut ──
// A full drive path (X:\ or X:/) to a .lnk file, at most 32767 bytes, no control characters and no quotes.
std::string parseShortcutPath(const nlohmann::json &params, std::string &path);

// ── hotkey.register / hotkey.unregister ──
// id: [A-Za-z0-9_-]{1,64}. The accelerator is parsed (accelerator.hpp); a refusal says why.
std::string parseHotkeyRegister(const nlohmann::json &params, std::string &id, ParsedAccelerator &accelerator);
std::string parseHotkeyId(const nlohmann::json &params, std::string &id);

// ── app.setLoginItem ──
// {openAtLogin: bool} (what studio-engine sends) or {open: bool}.
std::string parseLoginItem(const nlohmann::json &params, bool &open);

// HKCU\Software\Microsoft\Windows\CurrentVersion\Run value name, and its data: "<exe>" --minimize-to-tray
inline constexpr char kLoginItemName[] = "CertiFriedStudioApp";
std::string loginCommand(const std::string &exe);

// ── certifried-studio:// links ──
inline constexpr std::size_t kMaxLinkBytes = 2048;

// \\.\pipe\certifried-studio-app-link-<user SID>-<session id>: one per user and logon session (the scope of OBS's
// single-instance mutex), so another Windows user's app never shares it. Build rule D02's cf_link_pipe_name builds the
// same name. "" when `sid` is not S-<digits and dashes>.
std::string linkPipeName(const std::string &sid, unsigned long session);

// certifried-studio://... (scheme in any case), at most kMaxLinkBytes, printable ASCII only (0x21-0x7E, no quote):
// nothing the narrow (best-fit ANSI) argv could read differently from the wide command line (D02's cf_link_ok).
bool isStudioLink(const std::string &url);

// HKCU\Software\Classes\certifried-studio\shell\open\command: "<exe>" --cf-link "%1"
std::string linkCommand(const std::string &exe);

// The program of a command line: the first token, quoted or not ("" when there is none).
std::string commandExe(const std::string &command);

// True when the file name is Electron Studio's exe, "CertiFried Studio.exe" (any case, any folder).
bool isElectronStudioExe(const std::string &path);

// At start, whether the app writes its own link registration: never in portable mode; never while Electron Studio
// is installed (it registers itself; the app takes over only through app.registerLinks, Studio's "register links"
// button); otherwise only when the current command is not already the app's (case-insensitive).
bool shouldRegisterLinksAtStart(const std::string &currentCommand, const std::string &ourCommand,
				bool electronStudioInstalled, bool portable);

// The link on the app's own command line (CommandLineToArgvW): exactly [exe, "--cf-link", <link>], else "" (rule D03
// lets a --cf-link command line start only in that shape; any other exits before the app starts).
std::string argvLink(const std::vector<std::string> &args);

} // namespace cf
