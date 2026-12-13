#pragma once

// A worker thread that keeps this module loaded until it ends (Task 3.2). The probes call Windows and driver functions
// that can, rarely, block for a long time (a network drive that does not answer, a hung driver). A caller waits for such
// a thread only up to a deadline; if the thread is still inside the call when OBS unloads the plugin, the module must
// stay mapped until the call returns, or the thread would resume in freed code. So the thread takes a reference on its
// own module (GetModuleHandleExW) and drops it with FreeLibraryAndExitThread as its very last act.

#include <functional>

#include <windows.h>

namespace cf::guard {

// Runs fn on a new thread. Exceptions from fn are caught and dropped (they never leave the thread). On success returns
// true and, when thread is not null, a handle the caller must CloseHandle (it may wait on it first). On failure fn is
// not run and false is returned.
bool startPinnedThread(std::function<void()> fn, HANDLE *thread = nullptr);

} // namespace cf::guard
