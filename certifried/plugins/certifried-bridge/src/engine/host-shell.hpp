#pragma once

// Host methods that open things and start programs from the app's own process, outside studio-engine's job
// (Task 2.6 fix round 1, ruling R20 phase a). Rules: shell-rules.hpp.
//
//   shell.open {target}                         -> '' or the text of Windows' failure (Electron's shell.openPath);
//                                                 a target Studio may not open: error 'bad_params'
//   shell.launch {file, args[], cwd?, hidden?}  -> {pid}; wrong types: error 'bad_params'; refused: error
//                                                 'protected' (also cmd.exe, %ComSpec%, PowerShell); Windows failed:
//                                                 error 'failed'
//   shell.runScript {file, args[], cwd?}        (Task 2.10b) a batch file (.bat, .cmd) by its full drive path, run by
//                                                 Windows' own <System32>\cmd.exe, hidden, with every argument quoted
//                                                 for cmd (shell-rules.hpp scriptCommandLine) -> {pid} (cmd's); wrong
//                                                 types or a line over cmd's 8191 characters: 'bad_params'; % or a quote
//                                                 or a control character in the path or an argument, or not a batch
//                                                 file: 'protected'; Windows failed: 'failed'
//
// Any of them: at most 64 calls wait for the worker; one more is answered 'busy' at once (a call stuck in Windows holds
// the rest), and after stop 'host_stopping'.
//
// The calls run on one worker thread (COM apartment-threaded, no OLE1 DDE, as the engine's shell-worker.js), so a slow
// target never stalls the Qt thread; the reply is sent from there when Windows answers. Windows only.
//
// Phase (b), Task 2.10b: Studio's pc-run, programs, openPath, openExternal and showItemInFolder use these methods in the
// app; once that engine is pinned, the job changes from SILENT_BREAKAWAY_OK to BREAKAWAY_OK, so the engine's own helpers
// stay in the job.

#include "engine/host-methods.hpp"

#include <functional>
#include <memory>

namespace cf {

class ShellWorker;

// Registers shell.open, shell.launch and shell.runScript on `methods`. The returned worker must outlive their use; stop it at exit.
std::shared_ptr<ShellWorker> addShellMethods(HostMethods &methods);

// What became of a job handed to the worker.
enum class ShellPost { Queued, Stopping, Full };

// Runs `job` on the worker's thread (COM apartment-threaded), after the calls already queued. Stopping when the worker
// is gone or stopping, Full when 64 calls already wait; the job is then dropped. Task 2.8's shell.readShortcut runs
// here too.
ShellPost postToShellWorker(const std::weak_ptr<ShellWorker> &worker, std::function<void()> job);

// Answers a call the worker did not take: Full -> 'busy', Stopping -> 'host_stopping' (Queued: nothing).
void refuseShellPost(ShellPost why, const Reply &reply);

// Ends the worker: waits up to 1 s for a call in progress, then leaves it (a call stuck in Windows cannot be stopped;
// the thread owns everything it uses).
void stopShellWorker(const std::shared_ptr<ShellWorker> &worker);

} // namespace cf
