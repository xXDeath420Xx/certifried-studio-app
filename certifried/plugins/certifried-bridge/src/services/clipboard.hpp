#pragma once

// clipboard.write {text} (Task 2.8): Electron's clipboard.writeText. The text is cut to 2000 UTF-16 units, as
// main.js app:copy, and set with QGuiApplication::clipboard()->setText. Runs on the Qt thread (HostMethods are
// dispatched there).

#include "engine/host-methods.hpp"

namespace cf {

void addClipboardMethods(HostMethods &methods);

} // namespace cf
