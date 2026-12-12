#include "check.hpp"
#include "services/accelerator.hpp"

#include <string>

namespace {

bool is(const std::string &text, unsigned mods, unsigned vk)
{
	const cf::ParsedAccelerator a = cf::parseAccelerator(text);
	if (!a.ok || a.mods != mods || a.vk != vk) {
		std::fprintf(stderr, "  '%s' -> ok=%d mods=%u vk=0x%X (%s)\n", text.c_str(), a.ok, a.mods, a.vk,
			     a.error.c_str());
		return false;
	}
	return a.error.empty();
}

bool refused(const std::string &text)
{
	const cf::ParsedAccelerator a = cf::parseAccelerator(text);
	return !a.ok && !a.error.empty() && a.mods == 0 && a.vk == 0;
}

} // namespace

int main()
{
	using namespace cf;

	// The brief's three.
	CHECK(is("CommandOrControl+Shift+F13", kModControl | kModShift, 0x7C)); // VK_F13
	CHECK(is("Alt+Num5", kModAlt, 0x65));                                   // VK_NUMPAD5
	CHECK(is("MediaPlayPause", 0, 0xB3));                                   // VK_MEDIA_PLAY_PAUSE

	// What hotkeys.js normaliseAccelerator produces: Ctrl, Alt, Shift, Super in that order, then the key.
	CHECK(is("Ctrl+Shift+F1", kModControl | kModShift, 0x70));
	CHECK(is("Ctrl+Alt+Shift+Super+Z", kModControl | kModAlt | kModShift | kModWin, 'Z'));
	CHECK(is("Ctrl+A", kModControl, 'A'));
	CHECK(is("Alt+0", kModAlt, '0'));
	CHECK(is("Shift+9", kModShift, '9'));
	CHECK(is("F24", 0, 0x87));
	CHECK(is("F13", 0, 0x7C));
	CHECK(is("Ctrl+F12", kModControl, 0x7B));
	CHECK(is("num0", 0, 0x60));
	CHECK(is("num9", 0, 0x69));
	CHECK(is("numadd", 0, 0x6B));
	CHECK(is("numsub", 0, 0x6D));
	CHECK(is("nummult", 0, 0x6A));
	CHECK(is("numdiv", 0, 0x6F));
	CHECK(is("numdec", 0, 0x6E));
	CHECK(is("VolumeUp", 0, 0xAF));
	CHECK(is("VolumeDown", 0, 0xAE));
	CHECK(is("VolumeMute", 0, 0xAD));
	CHECK(is("MediaNextTrack", 0, 0xB0));
	CHECK(is("MediaPreviousTrack", 0, 0xB1));
	CHECK(is("MediaStop", 0, 0xB2));
	CHECK(is("Ctrl+Space", kModControl, 0x20));
	CHECK(is("Ctrl+Tab", kModControl, 0x09));
	CHECK(is("Ctrl+Enter", kModControl, 0x0D));
	CHECK(is("Ctrl+Return", kModControl, 0x0D));
	CHECK(is("Ctrl+Backspace", kModControl, 0x08));
	CHECK(is("Ctrl+Delete", kModControl, 0x2E));
	CHECK(is("Ctrl+Insert", kModControl, 0x2D));
	CHECK(is("Ctrl+Home", kModControl, 0x24));
	CHECK(is("Ctrl+End", kModControl, 0x23));
	CHECK(is("Ctrl+PageUp", kModControl, 0x21));
	CHECK(is("Ctrl+PageDown", kModControl, 0x22));
	CHECK(is("Ctrl+Up", kModControl, 0x26));
	CHECK(is("Ctrl+Down", kModControl, 0x28));
	CHECK(is("Ctrl+Left", kModControl, 0x25));
	CHECK(is("Ctrl+Right", kModControl, 0x27));
	CHECK(is("Ctrl+Escape", kModControl, 0x1B));
	CHECK(is("Ctrl+PrintScreen", kModControl, 0x2C));
	CHECK(is("Ctrl+Capslock", kModControl, 0x14));
	CHECK(is("Ctrl+Numlock", kModControl, 0x90));
	CHECK(is("Ctrl+Scrolllock", kModControl, 0x91));
	// Punctuation hotkeys.js passes through (US layout keys), and Plus = the =/+ key with Shift, as Electron.
	CHECK(is("Ctrl+-", kModControl, 0xBD));
	CHECK(is("Ctrl+=", kModControl, 0xBB));
	CHECK(is("Ctrl+,", kModControl, 0xBC));
	CHECK(is("Ctrl+.", kModControl, 0xBE));
	CHECK(is("Ctrl+/", kModControl, 0xBF));
	CHECK(is("Ctrl+;", kModControl, 0xBA));
	CHECK(is("Ctrl+'", kModControl, 0xDE));
	CHECK(is("Ctrl+[", kModControl, 0xDB));
	CHECK(is("Ctrl+]", kModControl, 0xDD));
	CHECK(is("Ctrl+\\", kModControl, 0xDC));
	CHECK(is("Ctrl+`", kModControl, 0xC0));
	CHECK(is("Ctrl+Plus", kModControl | kModShift, 0xBB));
	CHECK(is("Ctrl+!", kModControl | kModShift, '1'));
	CHECK(is("Ctrl+)", kModControl | kModShift, '0'));
	CHECK(is("Ctrl+?", kModControl | kModShift, 0xBF));
	CHECK(is("Ctrl+_", kModControl | kModShift, 0xBD));
	CHECK(is("Ctrl+~", kModControl | kModShift, 0xC0));
	CHECK(is("Ctrl+\"", kModControl | kModShift, 0xDE));

	// Case-insensitive; aliases; spaces around '+'; numpad spelled out; a repeated modifier is the same modifier.
	CHECK(is("ctrl+shift+f13", kModControl | kModShift, 0x7C));
	CHECK(is("CmdOrCtrl+a", kModControl, 'A'));
	CHECK(is("Control+b", kModControl, 'B'));
	CHECK(is("Option+c", kModAlt, 'C'));
	CHECK(is("Super+d", kModWin, 'D'));
	CHECK(is("Meta+e", kModWin, 'E'));
	CHECK(is("Win+f", kModWin, 'F'));
	CHECK(is(" Ctrl + Shift + F1 ", kModControl | kModShift, 0x70));
	CHECK(is("Alt+NUMPAD5", kModAlt, 0x65));
	CHECK(is("Alt+numpad7", kModAlt, 0x67));
	CHECK(is("Ctrl+Ctrl+X", kModControl, 'X'));
	CHECK(is("Esc", 0, 0x1B));
	CHECK(is("Ctrl+Del", kModControl, 0x2E));
	CHECK(is("Ctrl+Ins", kModControl, 0x2D));
	// Command/Cmd have no effect on Windows (Electron: N/A).
	CHECK(is("Command+F14", 0, 0x7D));
	CHECK(is("Cmd+Shift+G", kModShift, 'G'));

	// Refused: empty, only modifiers, two keys, unknown names, out of range, empty parts, AltGr, too long.
	CHECK(refused(""));
	CHECK(refused("   "));
	CHECK(refused("Ctrl"));
	CHECK(refused("Ctrl+Shift"));
	CHECK(refused("Ctrl+"));
	CHECK(refused("+A"));
	CHECK(refused("Ctrl++A"));
	CHECK(refused("Ctrl+A+B"));
	CHECK(refused("F13+F14"));
	CHECK(refused("Hyper+A"));
	CHECK(refused("Ctrl+F25"));
	CHECK(refused("Ctrl+F0"));
	CHECK(refused("Ctrl+num10"));
	CHECK(refused("Ctrl+AB"));
	CHECK(refused("AltGr+A"));
	CHECK(refused("Ctrl+\xC3\xA9"));            // é
	CHECK(refused(std::string("Ctrl+\0A", 7))); // NUL
	CHECK(refused("Ctrl+\tA"));
	CHECK(refused(std::string(101, 'A')));
	// 100 bytes is still read (spaces around the parts); 101 is not.
	CHECK(is("Ctrl+" + std::string(94, ' ') + "A", kModControl, 'A'));
	CHECK(refused("Ctrl+" + std::string(95, ' ') + "A"));

	return CHECK_RESULT();
}
