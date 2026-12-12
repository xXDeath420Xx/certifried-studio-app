#pragma once

// shell.readShortcut {path} -> {target, args, cwd, description, icon, iconIndex} (Task 2.8): Electron's
// shell.readShortcutLink, which Studio's pc-lists.js awaits for every Start-menu shortcut it scans.
//
// IShellLinkW + IPersistFile::Load(STGM_READ) on the shell worker's thread (host-shell.hpp: COM apartment-threaded),
// so a slow disk never stalls the Qt thread. Loading a .lnk never resolves or touches its target. Only full drive
// paths to .lnk files are read (service-rules.hpp parseShortcutPath); a shortcut Windows cannot read answers error
// 'failed' (Electron throws), which pc-lists.js treats as "no target".

#include "engine/host-methods.hpp"

#include <memory>

namespace cf {

class ShellWorker;

void addShortcutMethods(HostMethods &methods, std::weak_ptr<ShellWorker> worker);

} // namespace cf
