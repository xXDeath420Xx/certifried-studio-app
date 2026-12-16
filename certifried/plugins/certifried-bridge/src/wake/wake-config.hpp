#pragma once

// "Computer, open the Studio" (wake-to-open design, certifried/docs/specs/2026-12-16-wake-to-open-design.md): the
// bridge's side of the wake listener, certifried-wake.exe, which listens for the open phrase while the Studio is not
// running. The listener cannot resolve an OBS source, so the app writes out what it needs in the listener's own small
// file, %LOCALAPPDATA%\CertiFried Studio App\wake.json (written by the app only; the listener only reads it):
//
//   { "version": 1, "leadWord": "computer", "endpointId": "{0.0.1.00000000}.{...}" | "default",
//     "deviceName": "Microphone (USB Audio)" }
//
// leadWord is Studio's voice.pc.leadWord, read read-only from the engine's settings.json (plan ruling P5; the bridge
// never writes that file). endpointId is the Windows endpoint of the OBS source Studio's voice listens to, when that
// source is a wasapi_input_capture: its device id, or "communications" when the source follows OBS's "Default" (OBS
// opens Windows' default COMMUNICATIONS recording device for it, win-wasapi.cpp InitDevice: eCapture, eCommunications),
// so the listener hears the very mic Studio's voice does; "default" (Windows' default recording device, eConsole)
// otherwise.
//
// The switch (wake-switch.hpp) is one value under HKCU\Software\Microsoft\Windows\CurrentVersion\Run (plan ruling P3).
//
// No libobs, no registry: unit tested in tests/wake-config-test.cpp.

#include "wake-names.hpp" // certifried/shared

#include <nlohmann/json.hpp>

#include <cstddef>
#include <filesystem>
#include <string>

namespace cf {

// Names shared with the listener (Task 5) and the installer (Task 6): one header, certifried/shared/wake-names.hpp.
inline constexpr const wchar_t *kWakeRunValue = cf_wake_names::kRunValue;       // HKCU ...\Run value; present = on
inline constexpr const wchar_t *kWakeWindowClass = cf_wake_names::kWindowClass; // its hidden window; WM_CLOSE = quit
inline constexpr const wchar_t *kWakeMutex = cf_wake_names::kMutex;             // held while it runs
inline constexpr char kWakeMenuText[] = "Open the Studio by voice when it's closed"; // Tools > CertiFried Studio
inline constexpr char kWakeDefaultLeadWord[] = "computer";
// Windows' default recording device (eConsole), and its default communications device (eCommunications).
inline constexpr char kWakeDefaultEndpoint[] = "default";
inline constexpr char kWakeCommunicationsEndpoint[] = "communications";
// The engine's settings.json is a few tens of KB; anything above this is not read.
inline constexpr std::size_t kEngineSettingsMaxBytes = 8 * 1024 * 1024;

// The Windows endpoint an OBS source listens to, for wake.json: settings["device_id"] for a wasapi_input_capture when it
// is a non-empty endpoint id; "communications" when it is OBS's own "default" (OBS opens the default communications
// device for it); "default" for anything else.
std::string wakeEndpointFromSource(const std::string &sourceKind, const nlohmann::json &settings);

// Studio's voice.pc.leadWord, trimmed of white space; "computer" when it is missing, empty or not a string.
std::string wakeLeadWord(const nlohmann::json &engineSettings);

// Studio's voice.inputDeviceId (an OBS source name, or "communications"/"default"); "" when missing or not a string
// (mic.start's own meaning of "": the Mic/Aux source).
std::string wakeVoiceInput(const nlohmann::json &engineSettings);

// The engine's settings.json, read only (shared, never locked against Studio's own writes): the object, or {} when the
// file is missing, unreadable, too large or not a JSON object. Never throws.
nlohmann::json readEngineSettings(const std::filesystem::path &settingsFile);

// wakeLeadWord(readEngineSettings(settingsFile)).
std::string readWakeLeadWord(const std::filesystem::path &settingsFile);

// { "version": 1, "leadWord", "endpointId", "deviceName" }.
nlohmann::json makeWakeJson(const std::string &leadWord, const std::string &endpointId, const std::string &deviceName);

// Writes `j` to a temporary file next to `file`, then moves it over `file` (services/ws-config.hpp
// writeFileAtomically), so the listener reads either the earlier file or this one. Makes the folder. False on any
// error (logged by the caller); never throws. Safe from any thread (one write at a time).
bool writeWakeJsonAtomic(const std::filesystem::path &file, const nlohmann::json &j);

// <appDir>\bin\64bit\wake\certifried-wake.exe (cf_wake_names::kListenerInApp).
std::filesystem::path wakeExePath(const std::filesystem::path &appDir);

// The Run value's data: the listener's path in double quotes (it may hold spaces, as Program Files does).
std::wstring wakeRunCommand(const std::filesystem::path &appDir);

} // namespace cf
