#include "services/service-rules.hpp"

#include <set>

namespace cf {

using json = nlohmann::json;

namespace {

constexpr std::size_t kMaxFilters = 20;
constexpr std::size_t kMaxExtensions = 20;
constexpr std::size_t kMaxClipboardBytes = 1024 * 1024;
constexpr std::size_t kMaxPathBytes = 32767;

// A field that may be missing or null; else it must be a string. False for any other type.
bool optionalString(const json &params, const char *key, std::string &out)
{
	out.clear();
	const auto it = params.find(key);
	if (it == params.end() || it->is_null()) {
		return true;
	}
	if (!it->is_string()) {
		return false;
	}
	out = it->get<std::string>();
	return true;
}

bool requiredString(const json &params, const char *key, std::string &out)
{
	out.clear();
	const auto it = params.find(key); // end() when params is not an object
	if (it == params.end() || !it->is_string()) {
		return false;
	}
	out = it->get<std::string>();
	return true;
}

bool hasControl(const std::string &s)
{
	for (unsigned char c : s) {
		if (c < 0x20 || c == 0x7f) {
			return true;
		}
	}
	return false;
}

bool validId(const std::string &id)
{
	if (id.empty() || id.size() > 64) {
		return false;
	}
	for (char c : id) {
		const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
				c == '_' || c == '-';
		if (!ok) {
			return false;
		}
	}
	return true;
}

// The first `n` code points of valid UTF-8 (nlohmann::json only ever holds valid UTF-8).
std::string cutCodePoints(const std::string &s, std::size_t n)
{
	std::size_t count = 0;
	for (std::size_t i = 0; i < s.size(); ++i) {
		if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) {
			if (count == n) {
				return s.substr(0, i);
			}
			++count;
		}
	}
	return s;
}

std::size_t codePoints(const std::string &s)
{
	std::size_t count = 0;
	for (unsigned char c : s) {
		if ((c & 0xC0) != 0x80) {
			++count;
		}
	}
	return count;
}

// Control characters (C0 and DEL) as spaces; `keepNewlines` keeps \n.
std::string spaced(std::string s, bool keepNewlines)
{
	for (char &c : s) {
		const unsigned char u = static_cast<unsigned char>(c);
		if ((u < 0x20 || u == 0x7f) && !(keepNewlines && c == '\n')) {
			c = ' ';
		}
	}
	return s;
}

bool blank(const std::string &s)
{
	return s.find_first_not_of(" \n") == std::string::npos;
}

bool isDrivePath(const std::string &p)
{
	return p.size() >= 3 && ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':' &&
	       (p[2] == '\\' || p[2] == '/');
}

char lowerAscii(char c)
{
	return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// ASCII case-insensitive (paths and schemes; other bytes must match exactly).
bool endsWithNoCase(const std::string &s, const std::string &suffix)
{
	if (s.size() < suffix.size()) {
		return false;
	}
	for (std::size_t i = 0; i < suffix.size(); ++i) {
		if (lowerAscii(s[s.size() - suffix.size() + i]) != lowerAscii(suffix[i])) {
			return false;
		}
	}
	return true;
}

bool equalsNoCase(const std::string &a, const std::string &b)
{
	return a.size() == b.size() && endsWithNoCase(a, b);
}

std::string quoted(const std::string &exe)
{
	return "\"" + exe + "\"";
}

} // namespace

// ── dialog.open ──

std::string parseOpenDialog(const json &params, OpenDialogRequest &out)
{
	out = OpenDialogRequest();
	if (!params.is_object()) {
		return "dialog.open needs an object";
	}
	if (!optionalString(params, "title", out.title) || out.title.size() > 200 || hasControl(out.title)) {
		return "dialog.open: title must be a short line of text";
	}
	if (!optionalString(params, "buttonLabel", out.buttonLabel) || out.buttonLabel.size() > 60 ||
	    hasControl(out.buttonLabel)) {
		return "dialog.open: buttonLabel must be a short line of text";
	}
	if (!optionalString(params, "defaultPath", out.defaultPath) ||
	    (!out.defaultPath.empty() && (!isDrivePath(out.defaultPath) || out.defaultPath.size() > kMaxPathBytes ||
					  hasControl(out.defaultPath)))) {
		return "dialog.open: defaultPath must be a full path on a drive";
	}

	bool openFile = false, openDirectory = false, multi = false;
	const auto props = params.find("properties");
	if (props != params.end() && !props->is_null()) {
		if (!props->is_array() || props->size() > 20) {
			return "dialog.open: properties must be a list";
		}
		for (const json &p : *props) {
			if (!p.is_string()) {
				return "dialog.open: properties must be a list of names";
			}
			const std::string name = p.get<std::string>();
			openFile = openFile || name == "openFile";
			openDirectory = openDirectory || name == "openDirectory";
			multi = multi || name == "multiSelections";
		}
	}
	(void)openFile; // the default
	out.directory = openDirectory;
	out.multi = multi && !openDirectory;

	const auto filters = params.find("filters");
	if (filters != params.end() && !filters->is_null()) {
		if (!filters->is_array() || filters->size() > kMaxFilters) {
			return "dialog.open: filters must be a list of up to 20";
		}
		for (const json &f : *filters) {
			const auto name = f.find("name");
			const auto exts = f.find("extensions");
			if (!f.is_object() || name == f.end() || !name->is_string() || exts == f.end() ||
			    !exts->is_array() || exts->empty() || exts->size() > kMaxExtensions) {
				return "dialog.open: each filter needs {name, extensions:[...]}";
			}
			const std::string n = name->get<std::string>();
			if (n.empty() || n.size() > 100 || hasControl(n) ||
			    n.find_first_of("()") != std::string::npos) {
				return "dialog.open: a filter name must be a short line without brackets";
			}
			std::string patterns;
			for (const json &e : *exts) {
				if (!e.is_string()) {
					return "dialog.open: extensions must be text";
				}
				const std::string ext = e.get<std::string>();
				bool ok = !ext.empty() && ext.size() <= 16;
				for (char c : ext) {
					ok = ok && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
						    (c >= '0' && c <= '9') || c == '_' || c == '-');
				}
				if (ext == "*") {
					ok = true;
				}
				if (!ok) {
					return "dialog.open: an extension is letters and digits only (or *)";
				}
				if (!patterns.empty()) {
					patterns += ' ';
				}
				patterns += ext == "*" ? std::string("*") : "*." + ext;
			}
			out.nameFilters.push_back(n + " (" + patterns + ")");
		}
	}
	return std::string();
}

// ── prompt.show / prompt.close ──

std::string parsePromptShow(const json &params, PromptRequest &out)
{
	out = PromptRequest();
	if (!params.is_object()) {
		return "prompt.show needs an object";
	}
	if (!requiredString(params, "promptId", out.promptId) || !validId(out.promptId)) {
		return "prompt.show needs a promptId";
	}
	std::string kind;
	if (!optionalString(params, "kind", kind)) {
		return "prompt.show: kind must be text";
	}
	out.kind = kind == "text" || kind == "choice" ? kind : "yesno";

	std::string title;
	if (!optionalString(params, "title", title)) {
		return "prompt.show: title must be text";
	}
	out.title = cutCodePoints(spaced(title, false), 80);
	if (blank(out.title)) {
		out.title = "CertiFried Studio";
	}

	std::string message;
	if (!requiredString(params, "message", message)) {
		return "prompt.show needs a message";
	}
	out.message = cutCodePoints(spaced(message, true), 500);
	if (blank(out.message)) {
		return "prompt.show needs a message";
	}

	if (out.kind == "choice") {
		const auto choices = params.find("choices");
		if (choices == params.end() || !choices->is_array() || choices->size() < 2 || choices->size() > 6) {
			return "prompt.show: a choice needs 2 to 6 choices";
		}
		for (const json &c : *choices) {
			if (!c.is_string()) {
				return "prompt.show: choices must be text";
			}
			const std::string s = c.get<std::string>();
			const std::string label = spaced(s, false);
			if (blank(label) || codePoints(s) > 60) {
				return "prompt.show: each choice is 1 to 60 characters";
			}
			out.choices.push_back(s);
			out.choiceLabels.push_back(label);
		}
	}

	const auto timeout = params.find("timeoutMs");
	if (timeout != params.end() && timeout->is_number()) {
		const double ms = timeout->get<double>();
		out.timeoutMs = ms < kPromptMinMs   ? kPromptMinMs
				: ms > kPromptMaxMs ? kPromptMaxMs
						    : static_cast<int>(ms);
	}

	std::string theme;
	if (!optionalString(params, "theme", theme)) {
		theme.clear();
	}
	out.theme = theme == "light" || theme == "sand" ? theme : "dark";
	return std::string();
}

std::string parsePromptClose(const json &params, std::string &promptId)
{
	promptId.clear();
	std::string id;
	if (!requiredString(params, "promptId", id) || !validId(id)) {
		return "prompt.close needs a promptId";
	}
	promptId = id;
	return std::string();
}

json promptAnswer(const std::string *value)
{
	if (!value) {
		return json{{"value", nullptr}};
	}
	return json{{"value", cutCodePoints(*value, 200)}};
}

// ── clipboard.write ──

std::string parseClipboardWrite(const json &params, std::string &text)
{
	text.clear();
	std::string t;
	if (!requiredString(params, "text", t)) {
		return "clipboard.write needs {text}";
	}
	if (t.size() > kMaxClipboardBytes) {
		return "clipboard.write: the text is too long";
	}
	text = std::move(t);
	return std::string();
}

// ── shell.readShortcut ──

std::string parseShortcutPath(const json &params, std::string &path)
{
	path.clear();
	std::string p;
	if (!requiredString(params, "path", p)) {
		return "shell.readShortcut needs {path}";
	}
	if (!isDrivePath(p) || p.size() > kMaxPathBytes || hasControl(p) || p.find('"') != std::string::npos ||
	    !endsWithNoCase(p, ".lnk")) {
		return "shell.readShortcut reads only .lnk files on a drive (a full path)";
	}
	path = std::move(p);
	return std::string();
}

// ── hotkeys ──

std::string parseHotkeyRegister(const json &params, std::string &id, ParsedAccelerator &accelerator)
{
	id.clear();
	accelerator = ParsedAccelerator();
	std::string i, acc;
	if (!requiredString(params, "id", i) || !validId(i)) {
		return "hotkey.register needs an id";
	}
	if (!requiredString(params, "accelerator", acc)) {
		return "hotkey.register needs an accelerator";
	}
	const ParsedAccelerator parsed = parseAccelerator(acc);
	if (!parsed.ok) {
		return "hotkey.register: " + parsed.error;
	}
	id = std::move(i);
	accelerator = parsed;
	return std::string();
}

std::string parseHotkeyId(const json &params, std::string &id)
{
	id.clear();
	std::string i;
	if (!requiredString(params, "id", i) || !validId(i)) {
		return "hotkey.unregister needs an id";
	}
	id = std::move(i);
	return std::string();
}

// ── login item ──

std::string parseLoginItem(const json &params, bool &open)
{
	open = false;
	if (!params.is_object()) {
		return "app.setLoginItem needs {openAtLogin}";
	}
	for (const char *key : {"openAtLogin", "open"}) {
		const auto it = params.find(key);
		if (it != params.end()) {
			if (!it->is_boolean()) {
				return "app.setLoginItem: openAtLogin must be true or false";
			}
			open = it->get<bool>();
			return std::string();
		}
	}
	return "app.setLoginItem needs {openAtLogin}";
}

std::string loginCommand(const std::string &exe)
{
	return quoted(exe) + " --minimize-to-tray";
}

// ── links ──

bool isStudioLink(const std::string &url)
{
	static const std::string scheme = "certifried-studio://";
	if (url.size() <= scheme.size() || url.size() > kMaxLinkBytes) {
		return false;
	}
	if (!equalsNoCase(url.substr(0, scheme.size()), scheme)) {
		return false;
	}
	for (unsigned char c : url) {
		if (c < 0x21 || c > 0x7e || c == '"') {
			return false;
		}
	}
	return true;
}

std::string linkPipeName(const std::string &sid, unsigned long session)
{
	if (sid.size() < 3 || sid.size() > 200 || sid.compare(0, 2, "S-") != 0) {
		return std::string();
	}
	for (std::size_t i = 2; i < sid.size(); ++i) {
		if (!((sid[i] >= '0' && sid[i] <= '9') || sid[i] == '-')) {
			return std::string();
		}
	}
	return "\\\\.\\pipe\\certifried-studio-app-link-" + sid + "-" + std::to_string(session);
}

std::string linkCommand(const std::string &exe)
{
	return quoted(exe) + " --cf-link \"%1\"";
}

std::string commandExe(const std::string &command)
{
	const auto start = command.find_first_not_of(' ');
	if (start == std::string::npos) {
		return std::string();
	}
	if (command[start] == '"') {
		const auto end = command.find('"', start + 1);
		return end == std::string::npos ? std::string() : command.substr(start + 1, end - start - 1);
	}
	const auto end = command.find(' ', start);
	return command.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

bool isElectronStudioExe(const std::string &path)
{
	const auto slash = path.find_last_of("\\/");
	const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
	return equalsNoCase(name, "CertiFried Studio.exe");
}

bool shouldRegisterLinksAtStart(const std::string &currentCommand, const std::string &ourCommand,
				bool electronStudioInstalled, bool portable)
{
	if (portable || electronStudioInstalled) {
		return false;
	}
	return !equalsNoCase(currentCommand, ourCommand);
}

std::string argvLink(const std::vector<std::string> &args)
{
	if (args.size() != 3 || args[1] != "--cf-link" || !isStudioLink(args[2])) {
		return std::string();
	}
	return args[2];
}

} // namespace cf
