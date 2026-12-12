#pragma once

// dialog.open {properties, filters?, title?, defaultPath?, buttonLabel?} -> {canceled, filePaths} (Task 2.8):
// Electron's dialog.showOpenDialog, as Studio uses it ("Pick a folder Studio may use", "Pick a program" with
// Programs (*.exe *.bat *.cmd), "Pick a folder for PC voice commands").
//
// A QFileDialog over the main window, opened with open() (no nested event loop on the Qt thread). The reply goes back
// when the person picks or cancels; studio-engine waits without a time limit. At most 4 are open at once (a fifth
// answers error 'busy', which the engine reads as canceled). Paths come back with Windows separators, as Electron's.

#include "engine/host-methods.hpp"

namespace cf {

void addDialogMethods(HostMethods &methods);

} // namespace cf
