#pragma once

// The "Veyra (enhanced capture)" source's rules on what other processes and plugins answer (Task 5.4): the bridge's
// certifried_veyra_ensure / certifried_veyra_info JSON, headless Veyra's control API answers (veyra-fork
// docs/HEADLESS.md), the performance guard's performance_guard_latest JSON, and the gating (spec 6.5). Everything here
// is untrusted input: every field is type-checked and size-capped, and nothing throws. No libobs: unit tested in
// tests/control-rules-test.cpp.

#include "header-check.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cf::veyra {

// ---- The source's own settings ---------------------------------------------------------------------------------------

struct SourceSettings {
	std::string device;  // a /devices id, or "" for the device Veyra used last
	std::string preset;  // a /presets name, or "" for Veyra's current effects
	bool keepRunning = false;
	int stopDelaySeconds = 10; // 0..600
	bool rest = true; // "Rest while nothing is live, recorded or on screen" (rest-gate.hpp)
};
// The source's settings JSON (obs_data_get_json). Security ruling: nothing here names where Veyra is installed. Scene
// collections are shared and imported, so a folder in them would choose where Veyra's runtime DLLs load from; a
// "veyra_folder" key left by an earlier beta is ignored. The install comes only from the bridge (its own lookup, or
// the folder chosen with the app's own picker).
SourceSettings parseSourceSettings(std::string_view settingsJson);

// ---- The bridge (certifried-bridge src/veyra/veyra-host.hpp) --------------------------------------------------------

struct InstallInfo {
	bool found = false;
	bool nvidia = false, amd = false, intel = false; // runtime families present in the install
};

struct BridgeAnswer {
	ChildState state = ChildState::NoBridge;
	std::string text; // plain words for Failed; empty otherwise
	InstallInfo install;
	// Only with state Ready (ensure): where the control API listens and how to reach it. Never log the token.
	int port = 0;
	std::string session; // 16 hex digits
	std::string token;   // 16..256 of [A-Za-z0-9-_.~+/=]
};

// Any JSON the bridge's procs return. A Ready answer without a valid port, session and token is Failed; one with none of
// the three (certifried_veyra_info's answer while Veyra runs) is ReadyElsewhere (final review m7).
BridgeAnswer parseBridgeAnswer(std::string_view json);

bool validSession(std::string_view s);
bool validToken(std::string_view s);

// ---- The control API (veyra-fork docs/HEADLESS.md) -------------------------------------------------------------------

enum class VeyraState { Unknown, Idle, Starting, Running, Stopping, DeviceBusy, Error };

struct VeyraStatus {
	VeyraState state = VeyraState::Unknown;
	std::string device, preset; // at most 256 bytes each
	std::string statusText;     // at most 512 bytes, safe text
	std::string errorCode;      // [a-z_], at most 64; empty when none
	double fps = 0;             // 0..1000
	uint32_t width = 0, height = 0;
};
// GET /status (and /start's, /stop's body). nullopt: not an object.
std::optional<VeyraStatus> parseStatus(std::string_view json);

struct VeyraDevice {
	std::string id, name; // at most 512 bytes each
	bool selected = false;
};
struct DeviceList {
	std::vector<VeyraDevice> devices; // at most 64
	bool stale = true, refreshing = false;
};
std::optional<DeviceList> parseDevices(std::string_view json);
// GET /presets: at most 256 names of at most 256 bytes.
std::optional<std::vector<std::string>> parsePresets(std::string_view json);

// The body of POST /start ({} when both are empty) and POST /preset.
std::string startBody(const std::string &device, const std::string &preset);
std::string presetBody(const std::string &name);

// What an answer to POST /start means for the source.
enum class StartOutcome {
	Accepted,       // 202 (starting), 200 (device_busy: it starts by itself once the window closes), 409 "starting"
	RuntimeMissing, // 409 runtime_missing: no Veyra install
	Refused,        // another 4xx: the message says why (a preset that cannot apply, ...); not retried by itself
	Retry,          // 5xx, no answer, a timeout: try again later
	AuthFailed,     // 401/403: the bridge's token or Host is wrong (a bridge restart fixes it)
};
struct StartAnswer {
	StartOutcome outcome = StartOutcome::Retry;
	std::string code, message; // from an error body, capped
};
// `answered` false: no HTTP answer (refused, reset, timed out).
StartAnswer classifyStart(bool answered, int status, std::string_view body);

// ---- The performance guard (performance_guard_latest; guard src/core/fix-rules.hpp latestJson) ----------------------

struct GuardView {
	bool haveFacts = false;
	GpuVendorId vendor = GpuVendorId::Unknown;
	std::string gpuName;
	bool atLimit = false; // the latest window has gpu_saturated or vram_pressure
};
GuardView parseGuard(std::string_view json);

// ---- Gating (spec 6.5) -------------------------------------------------------------------------------------------------

struct Gate {
	bool available = false;
	std::string reason;  // empty when available: kTextInstall, or kTextUnsupportedGpu
	bool installLink = false; // offer the official Veyra releases page
	bool atLimit = false;     // warn with kTextAtLimit
};
// Not available when there is no Veyra install, or when the guard's facts show no supported path: an NVIDIA RTX card
// with NGX runtimes in the install, or an AMD or Intel card with FidelityFX or XeSS in it. Without the guard's facts
// (not probed yet, or the guard is off) any runtime family in the install counts.
Gate gate(const InstallInfo &install, const GuardView &guard);

inline constexpr const char *kVeyraReleasesUrl = "https://github.com/Likely7/Veyra-NRVideo/releases";

} // namespace cf::veyra
