#pragma once

// Host methods that open things and start programs from the app's own process, outside studio-engine's job
// (Task 2.6 fix round 1, ruling R20 phase a). Rules: shell-rules.hpp.
//
//   shell.open {target}                         -> '' or the text of Windows' failure (Electron's shell.openPath);
//                                                 a target Studio may not open: error 'bad_params'
//   shell.launch {file, args[], cwd?, hidden?}  -> {pid}; wrong types: error 'bad_params'; refused: error
//                                                 'protected' (also cmd.exe, %ComSpec%, PowerShell); Windows failed:
//                                                 error 'failed'
//
// The calls run on one worker thread (COM apartment-threaded, no OLE1 DDE, as the engine's shell-worker.js), so a slow
// target never stalls the Qt thread; the reply is sent from there when Windows answers. Windows only.
//
// Phase (b), Task 2.10's Studio landing: Studio's pc-run, programs, openPath and openExternal switch to these methods,
// and the job changes from SILENT_BREAKAWAY_OK to BREAKAWAY_OK, so the engine's own helpers stay in the job.

#include "engine/host-methods.hpp"

#include <memory>

namespace cf {

class ShellWorker;

// Registers shell.open and shell.launch on `methods`. The returned worker must outlive their use; stop it at exit.
std::shared_ptr<ShellWorker> addShellMethods(HostMethods &methods);

// Ends the worker: waits up to 1 s for a call in progress, then leaves it (a call stuck in Windows cannot be stopped;
// the thread owns everything it uses).
void stopShellWorker(const std::shared_ptr<ShellWorker> &worker);

} // namespace cf
