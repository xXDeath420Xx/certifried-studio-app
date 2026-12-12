#pragma once

// Electron accelerator strings for global hotkeys (Task 2.8): what Studio's hotkeys.js hands globalShortcut.register
// (normaliseAccelerator: "Ctrl+Shift+F1", "Alt+num5", "MediaPlayPause", ...), parsed the way Electron does on Windows,
// into RegisterHotKey's modifiers and virtual-key code. No Windows headers: unit tested in tests/accelerator-test.cpp.
//
// Grammar (case-insensitive, Electron's docs/tutorial/keyboard-shortcuts.md): modifiers joined to exactly one key by
// '+'.
//   modifiers  Control/Ctrl, CommandOrControl/CmdOrCtrl (Ctrl on Windows), Alt, Option (Alt), Shift,
//              Super/Meta/Win (the Windows key). Command/Cmd have no effect on Windows (Electron: "N/A"), so they add
//              nothing. AltGr cannot be registered on Windows: refused.
//   keys       A-Z, 0-9, F1-F24; num0-num9 (also numpad0-numpad9), numdec, numadd, numsub, nummult, numdiv;
//              Plus (the =/+ key with Shift, as Electron), Space, Tab, Capslock, Numlock, Scrolllock, Backspace,
//              Delete/Del, Insert/Ins, Return/Enter, Up, Down, Left, Right, Home, End, PageUp, PageDown, Escape/Esc,
//              VolumeUp, VolumeDown, VolumeMute, MediaNextTrack, MediaPreviousTrack, MediaStop, MediaPlayPause,
//              PrintScreen; punctuation - = , . / ; ' [ ] \ ` and the shifted ones ) ! @ # $ % ^ & * ( : < _ > ? ~ {
//              | } " (their key with Shift, US layout, as Electron).
//   A key on its own (no modifier) is allowed, as in Electron; Studio itself only binds F13-F24, numpad and media
//   keys that way.

#include <string>

namespace cf {

// RegisterHotKey's fsModifiers bits (winuser.h MOD_*).
inline constexpr unsigned kModAlt = 0x0001;
inline constexpr unsigned kModControl = 0x0002;
inline constexpr unsigned kModShift = 0x0004;
inline constexpr unsigned kModWin = 0x0008;

struct ParsedAccelerator {
	bool ok = false;
	unsigned mods = 0; // kMod* bits
	unsigned vk = 0;   // Windows virtual-key code
	std::string error; // why it was refused (when !ok)
};

// Never throws. At most 100 bytes are looked at; anything longer is refused.
ParsedAccelerator parseAccelerator(const std::string &accelerator);

} // namespace cf
