#pragma once

// Tools > CertiFried Studio > "Open the Studio by voice when it's closed" (wake-to-open design, "The setting"): the
// switch is the value "CertiFried Studio wake" under HKCU\Software\Microsoft\Windows\CurrentVersion\Run, data
// "<app>\bin\64bit\wake\certifried-wake.exe" in quotes (plan ruling P3: present = on; there is no second copy of the
// setting). Off by default. The listener's tray "Turn off" deletes the same value.
//
// Registry, process and COM work: Windows only, in the plugin (not certifried-bridge-core), never run by the tests.

#include <filesystem>
#include <string>

namespace cf {

// %LOCALAPPDATA%\CertiFried Studio App\wake.json; empty when Windows gives no local app data folder.
std::filesystem::path wakeJsonPath();

// True when the Run value exists.
bool wakeSwitchOn();

// On: writes the Run value, then starts the listener now (detached, inheriting no handles, never elevated). Off:
// removes the Run value (missing is fine), then asks a running listener to quit (WM_CLOSE to its window class
// CertiFriedWake). Returns false only when the Run value could not be changed; the listener not starting (not in this
// build, already running, the app itself running as administrator) or not being found is logged, never a failure.
// startsAtSignInOnly (optional): set to true when the Run value was written but the listener was not started because
// the app runs as administrator (the caller tells the person it starts at the next sign-in); false otherwise.
bool setWakeSwitch(bool on, const std::filesystem::path &appDir, bool *startsAtSignInOnly = nullptr);

// The Windows name of a capture endpoint ("Microphone (USB Audio)"); for "default", the current default recording
// device's (eConsole), for "communications" the default communications one's (eCommunications). "" when Windows does
// not know it. Any thread (initialises COM for the call when the thread has none).
std::string wakeEndpointName(const std::string &endpointId);

} // namespace cf
