#pragma once

// GPU priority explanation and "Restart elevated" (Task 3.4, spec 10.1).
//
// OBS raises its graphics priority at start-up (official libobs-d3d11.dll, set_priority) only when it runs elevated; it
// logs "D3D11 GPU priority setup success" or "... failed (not admin?)". The guard reads this run's OBS log once, and the
// dock explains the trade-off and offers "Restart elevated" when the success line is absent, OBS's attempt was refused
// for want of administrator rights, this copy is not elevated, and frames were late to render this run (rules in
// core/plugin-rules.hpp offerElevation).
//
// "Restart elevated" asks Windows (ShellExecuteExW "runas": the normal UAC prompt, every time) to start this exe with
// "--cf-wait-pid=<this pid>" (certifried/shared/elevation.hpp); only when Windows started it does this copy close
// gracefully (the main window's close, as a person would). The elevated copy waits for this one to end before its
// single-instance checks (rule E02). Declined or failed: this copy stays open and says so. Never while an output runs
// (the dock's button follows outputsBusyForReset()). No scheduled task, no silent elevated start, ever.

#include "plugin-rules.hpp"

#include <windows.h>

#include <filesystem>
#include <functional>
#include <string>

namespace cf::guard {

// <config root> (obs_module_config_path("") is <root>\plugin_config\performance-guard\); empty when unknown.
std::filesystem::path guardConfigRoot();

// What this run's OBS log says about the GPU priority: the newest "YYYY-MM-DD HH-MM-SS.txt" in logsDir written since
// this process started, its first 1 MiB. Absent when there is none or it cannot be read. Any thread (file reads only).
GpuPriority readGpuPriority(const std::filesystem::path &logsDir);

// The plain explanation the dock shows above the button.
const char *elevationExplanation();

// Starts the elevated copy on a worker thread (ShellExecuteExW can block while Windows shows its prompt). done(error)
// is handed to post() once Windows answered: ERROR_SUCCESS when the elevated copy was started, ERROR_CANCELLED when the
// person said no, anything else when it could not start. False (and nothing happens) while an earlier request is still
// waiting for Windows. parent: the window Windows puts its prompt in front of.
bool restartElevated(HWND parent, std::function<void(std::function<void()>)> post, std::function<void(DWORD)> done);

// One plain sentence for a restartElevated() result other than ERROR_SUCCESS.
std::string restartErrorText(DWORD error);

} // namespace cf::guard
