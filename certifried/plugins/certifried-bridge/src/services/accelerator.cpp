#include "services/accelerator.hpp"

#include <cstddef>

namespace cf {

namespace {

constexpr std::size_t kMaxAcceleratorBytes = 100;

struct Named {
	const char *name; // lower case
	unsigned vk;
	bool shift; // Electron adds Shift for this key (Plus, shifted punctuation)
};

// Windows virtual-key codes (winuser.h VK_*), by Electron's key names. Single characters are listed too, so the
// whole table is one lookup.
constexpr Named kKeys[] = {
	{"plus", 0xBB, true},
	{"space", 0x20, false},
	{"tab", 0x09, false},
	{"capslock", 0x14, false},
	{"numlock", 0x90, false},
	{"scrolllock", 0x91, false},
	{"backspace", 0x08, false},
	{"delete", 0x2E, false},
	{"del", 0x2E, false},
	{"insert", 0x2D, false},
	{"ins", 0x2D, false},
	{"return", 0x0D, false},
	{"enter", 0x0D, false},
	{"up", 0x26, false},
	{"down", 0x28, false},
	{"left", 0x25, false},
	{"right", 0x27, false},
	{"home", 0x24, false},
	{"end", 0x23, false},
	{"pageup", 0x21, false},
	{"pagedown", 0x22, false},
	{"escape", 0x1B, false},
	{"esc", 0x1B, false},
	{"volumeup", 0xAF, false},
	{"volumedown", 0xAE, false},
	{"volumemute", 0xAD, false},
	{"medianexttrack", 0xB0, false},
	{"mediaprevioustrack", 0xB1, false},
	{"mediastop", 0xB2, false},
	{"mediaplaypause", 0xB3, false},
	{"printscreen", 0x2C, false},
	{"numdec", 0x6E, false},
	{"numadd", 0x6B, false},
	{"numsub", 0x6D, false},
	{"nummult", 0x6A, false},
	{"numdiv", 0x6F, false},
	// punctuation (US layout, as Electron's KeyboardCodeFromCharCode)
	{"-", 0xBD, false},
	{"=", 0xBB, false},
	{",", 0xBC, false},
	{".", 0xBE, false},
	{"/", 0xBF, false},
	{";", 0xBA, false},
	{"'", 0xDE, false},
	{"[", 0xDB, false},
	{"]", 0xDD, false},
	{"\\", 0xDC, false},
	{"`", 0xC0, false},
	{")", '0', true},
	{"!", '1', true},
	{"@", '2', true},
	{"#", '3', true},
	{"$", '4', true},
	{"%", '5', true},
	{"^", '6', true},
	{"&", '7', true},
	{"*", '8', true},
	{"(", '9', true},
	{":", 0xBA, true},
	{"<", 0xBC, true},
	{"_", 0xBD, true},
	{">", 0xBE, true},
	{"?", 0xBF, true},
	{"~", 0xC0, true},
	{"{", 0xDB, true},
	{"|", 0xDC, true},
	{"}", 0xDD, true},
	{"\"", 0xDE, true},
};

struct Modifier {
	const char *name; // lower case
	unsigned mod;     // 0: accepted, adds nothing on Windows
};

constexpr Modifier kModifiers[] = {
	{"control", kModControl},   {"ctrl", kModControl}, {"commandorcontrol", kModControl},
	{"cmdorctrl", kModControl}, {"alt", kModAlt},      {"option", kModAlt},
	{"shift", kModShift},       {"super", kModWin},    {"meta", kModWin},
	{"win", kModWin},           {"command", 0},        {"cmd", 0},
};

std::string lower(const std::string &s)
{
	std::string out = s;
	for (char &c : out) {
		if (c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c - 'A' + 'a');
		}
	}
	return out;
}

std::string trimSpaces(const std::string &s)
{
	const auto first = s.find_first_not_of(' ');
	if (first == std::string::npos) {
		return std::string();
	}
	const auto last = s.find_last_not_of(' ');
	return s.substr(first, last - first + 1);
}

// "1".."24" -> 1..24, else 0.
unsigned smallNumber(const std::string &s, std::size_t from)
{
	if (from >= s.size() || s.size() - from > 2) {
		return 0;
	}
	unsigned n = 0;
	for (std::size_t i = from; i < s.size(); ++i) {
		if (s[i] < '0' || s[i] > '9') {
			return 0;
		}
		n = n * 10 + static_cast<unsigned>(s[i] - '0');
	}
	return s[from] == '0' ? 0 : n;
}

// The key's virtual-key code (and whether Electron adds Shift), from its lower-case name; false when unknown.
bool keyCode(const std::string &k, unsigned &vk, bool &shift)
{
	shift = false;
	if (k.size() == 1 && ((k[0] >= 'a' && k[0] <= 'z') || (k[0] >= '0' && k[0] <= '9'))) {
		vk = k[0] >= 'a' ? static_cast<unsigned>(k[0] - 'a' + 'A') : static_cast<unsigned>(k[0]);
		return true;
	}
	if (k.size() >= 2 && k[0] == 'f') {
		const unsigned n = smallNumber(k, 1);
		if (n >= 1 && n <= 24) {
			vk = 0x70 + (n - 1); // VK_F1..VK_F24
			return true;
		}
	}
	// num0-num9 (Electron), numpad0-numpad9 (hotkeys.js accepts both spellings)
	for (const char *prefix : {"numpad", "num"}) {
		const std::string p(prefix);
		if (k.size() == p.size() + 1 && k.compare(0, p.size(), p) == 0 && k.back() >= '0' && k.back() <= '9') {
			vk = 0x60 + static_cast<unsigned>(k.back() - '0'); // VK_NUMPAD0..9
			return true;
		}
	}
	for (const Named &n : kKeys) {
		if (k == n.name) {
			vk = n.vk;
			shift = n.shift;
			return true;
		}
	}
	return false;
}

ParsedAccelerator refuse(std::string why)
{
	ParsedAccelerator r;
	r.error = std::move(why);
	return r;
}

} // namespace

ParsedAccelerator parseAccelerator(const std::string &accelerator)
{
	if (accelerator.size() > kMaxAcceleratorBytes) {
		return refuse("the shortcut is too long");
	}
	for (unsigned char c : accelerator) {
		if (c < 0x20 || c >= 0x7f) {
			return refuse("the shortcut has characters a key name never has");
		}
	}
	if (trimSpaces(accelerator).empty()) {
		return refuse("no shortcut given");
	}

	unsigned mods = 0;
	bool haveKey = false;
	unsigned vk = 0;
	std::size_t start = 0;
	for (;;) {
		const std::size_t plus = accelerator.find('+', start);
		const std::string part = lower(trimSpaces(
			accelerator.substr(start, plus == std::string::npos ? std::string::npos : plus - start)));
		if (part.empty()) {
			return refuse("the shortcut has an empty part (write + as Plus)");
		}
		bool isModifier = false;
		for (const Modifier &m : kModifiers) {
			if (part == m.name) {
				mods |= m.mod;
				isModifier = true;
				break;
			}
		}
		if (!isModifier) {
			if (part == "altgr") {
				return refuse("AltGr cannot be part of a global shortcut on Windows");
			}
			if (haveKey) {
				return refuse("a shortcut has one key besides Ctrl, Alt, Shift and Super");
			}
			bool shift = false;
			if (!keyCode(part, vk, shift)) {
				return refuse("unknown key in the shortcut");
			}
			if (shift) {
				mods |= kModShift;
			}
			haveKey = true;
		}
		if (plus == std::string::npos) {
			break;
		}
		start = plus + 1;
	}
	if (!haveKey) {
		return refuse("the shortcut needs a key besides Ctrl, Alt, Shift and Super");
	}
	ParsedAccelerator r;
	r.ok = true;
	r.mods = mods;
	r.vk = vk;
	return r;
}

} // namespace cf
