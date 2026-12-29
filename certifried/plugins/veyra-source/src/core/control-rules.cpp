#include "control-rules.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>

namespace cf::veyra {

using nlohmann::json;

namespace {

constexpr std::size_t kMaxJson = 256 * 1024;

// Parses without throwing; a non-object, broken or oversized text is null.
json parseObject(std::string_view text)
{
	if (text.empty() || text.size() > kMaxJson) {
		return nullptr;
	}
	json j = json::parse(text.begin(), text.end(), nullptr, false);
	return j.is_object() ? j : json(nullptr);
}

// A string member made safe (control characters and invalid UTF-8 become '?'), at most `max` bytes, or "".
std::string text(const json &o, const char *key, std::size_t max)
{
	const auto it = o.find(key);
	if (it == o.end() || !it->is_string()) {
		return {};
	}
	const std::string &s = it->get_ref<const std::string &>();
	return safeText(s.data(), s.size(), max);
}

bool flag(const json &o, const char *key)
{
	const auto it = o.find(key);
	return it != o.end() && it->is_boolean() && it->get<bool>();
}

// An unsigned member within [lo, hi], else `fallback`.
uint64_t number(const json &o, const char *key, uint64_t lo, uint64_t hi, uint64_t fallback)
{
	const auto it = o.find(key);
	if (it == o.end() || !it->is_number_integer() || it->is_number_float()) {
		return fallback;
	}
	if (it->is_number_unsigned()) {
		const uint64_t v = it->get<uint64_t>();
		return v >= lo && v <= hi ? v : fallback;
	}
	const int64_t v = it->get<int64_t>();
	return v >= 0 && static_cast<uint64_t>(v) >= lo && static_cast<uint64_t>(v) <= hi ? static_cast<uint64_t>(v)
											   : fallback;
}

bool codeChars(const std::string &s)
{
	return !s.empty() && s.size() <= 64 &&
	       std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || c == '_'; });
}

std::string dumpSafe(const json &j)
{
	return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

} // namespace

SourceSettings parseSourceSettings(std::string_view settingsJson)
{
	SourceSettings s;
	const json o = parseObject(settingsJson);
	if (!o.is_object()) {
		return s;
	}
	s.device = text(o, "device", 512);
	s.preset = text(o, "preset", 256);
	s.keepRunning = flag(o, "keep_running");
	s.stopDelaySeconds = static_cast<int>(number(o, "stop_delay", 0, 600, 10));
	const auto rest = o.find("rest_unseen");
	s.rest = rest == o.end() || !rest->is_boolean() || rest->get<bool>();
	return s;
}

bool validSession(std::string_view s)
{
	return s.size() == 16 && std::all_of(s.begin(), s.end(), [](char c) {
		       return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
	       });
}

bool validToken(std::string_view s)
{
	static constexpr std::string_view extra = "-_.~+/=";
	return s.size() >= 16 && s.size() <= 256 && std::all_of(s.begin(), s.end(), [](char c) {
		       return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
			      extra.find(c) != std::string_view::npos;
	       });
}

BridgeAnswer parseBridgeAnswer(std::string_view jsonText)
{
	BridgeAnswer a;
	const json o = parseObject(jsonText);
	if (!o.is_object()) {
		return a; // NoBridge
	}
	const std::string state = text(o, "state", 32);
	if (state == "no_exe") {
		a.state = ChildState::NoExe;
	} else if (state == "no_install") {
		a.state = ChildState::NoInstall;
	} else if (state == "off") {
		a.state = ChildState::Off;
	} else if (state == "starting") {
		a.state = ChildState::Starting;
	} else if (state == "ready") {
		a.state = ChildState::Ready;
	} else if (state == "failed") {
		a.state = ChildState::Failed;
	} else {
		a.state = ChildState::Unknown;
	}
	a.text = text(o, "text", 512);
	const auto inst = o.find("install");
	if (inst != o.end() && inst->is_object()) {
		a.install.found = flag(*inst, "found");
		a.install.nvidia = flag(*inst, "nvidia");
		a.install.amd = flag(*inst, "amd");
		a.install.intel = flag(*inst, "intel");
	}
	// Final review m7: "ready" with no connection at all is the info proc's answer (it never carries one): Veyra runs,
	// for another source. A connection that is there but not usable is still Failed.
	if (a.state == ChildState::Ready && !o.contains("port") && !o.contains("session") && !o.contains("token")) {
		a.state = ChildState::ReadyElsewhere;
	}
	if (a.state == ChildState::Ready) {
		const auto port = number(o, "port", 1, 65535, 0);
		const auto session = o.find("session");
		const auto token = o.find("token");
		const bool ok = port != 0 && session != o.end() && session->is_string() &&
				validSession(session->get_ref<const std::string &>()) && token != o.end() &&
				token->is_string() && validToken(token->get_ref<const std::string &>());
		if (ok) {
			a.port = static_cast<int>(port);
			a.session = session->get<std::string>();
			a.token = token->get<std::string>();
		} else {
			a.state = ChildState::Failed;
		}
	}
	return a;
}

std::optional<VeyraStatus> parseStatus(std::string_view jsonText)
{
	const json o = parseObject(jsonText);
	if (!o.is_object()) {
		return std::nullopt;
	}
	VeyraStatus s;
	const std::string state = text(o, "state", 32);
	if (state == "idle") {
		s.state = VeyraState::Idle;
	} else if (state == "starting") {
		s.state = VeyraState::Starting;
	} else if (state == "running") {
		s.state = VeyraState::Running;
	} else if (state == "stopping") {
		s.state = VeyraState::Stopping;
	} else if (state == "device_busy") {
		s.state = VeyraState::DeviceBusy;
	} else if (state == "error") {
		s.state = VeyraState::Error;
	}
	s.device = text(o, "device", 256);
	s.preset = text(o, "preset", 256);
	s.statusText = text(o, "statusText", 512);
	const std::string code = text(o, "errorCode", 64);
	s.errorCode = codeChars(code) ? code : std::string();
	const auto fps = o.find("fps");
	if (fps != o.end() && fps->is_number()) {
		const double v = fps->get<double>();
		s.fps = std::isfinite(v) && v >= 0 && v <= 1000 ? v : 0;
	}
	s.width = static_cast<uint32_t>(number(o, "width", 0, kMaxSide, 0));
	s.height = static_cast<uint32_t>(number(o, "height", 0, kMaxSide, 0));
	return s;
}

std::optional<DeviceList> parseDevices(std::string_view jsonText)
{
	const json o = parseObject(jsonText);
	if (!o.is_object()) {
		return std::nullopt;
	}
	DeviceList d;
	d.stale = !o.contains("stale") || flag(o, "stale");
	d.refreshing = flag(o, "refreshing");
	const auto list = o.find("devices");
	if (list != o.end() && list->is_array()) {
		for (const json &e : *list) {
			if (d.devices.size() >= 64) {
				break;
			}
			if (!e.is_object()) {
				continue;
			}
			VeyraDevice v;
			v.id = text(e, "id", 512);
			v.name = text(e, "name", 512);
			v.selected = flag(e, "selected");
			if (!v.id.empty() || !v.name.empty()) {
				d.devices.push_back(std::move(v));
			}
		}
	}
	return d;
}

std::optional<std::vector<std::string>> parsePresets(std::string_view jsonText)
{
	const json o = parseObject(jsonText);
	if (!o.is_object()) {
		return std::nullopt;
	}
	std::vector<std::string> out;
	const auto list = o.find("presets");
	if (list != o.end() && list->is_array()) {
		for (const json &e : *list) {
			if (out.size() >= 256) {
				break;
			}
			if (!e.is_string()) {
				continue;
			}
			const json holder = {{"n", e}};
			std::string name = text(holder, "n", 256);
			if (!name.empty()) {
				out.push_back(std::move(name));
			}
		}
	}
	return out;
}

std::string startBody(const std::string &device, const std::string &preset)
{
	json o = json::object();
	if (!device.empty()) {
		o["device"] = device;
	}
	if (!preset.empty()) {
		o["preset"] = preset;
	}
	return dumpSafe(o);
}

std::string presetBody(const std::string &name)
{
	return dumpSafe(json{{"name", name}});
}

StartAnswer classifyStart(bool answered, int status, std::string_view body)
{
	StartAnswer a;
	if (!answered) {
		a.outcome = StartOutcome::Retry;
		return a;
	}
	const json o = parseObject(body);
	if (o.is_object()) {
		const std::string code = text(o, "error", 64);
		a.code = codeChars(code) ? code : std::string();
		a.message = text(o, "message", 512);
	}
	if (status == 200 || status == 202) {
		a.outcome = StartOutcome::Accepted;
	} else if (status == 401 || status == 403) {
		a.outcome = StartOutcome::AuthFailed;
	} else if (status == 409 && a.code == "starting") {
		// Right after launch the exe may already be resuming the last capture by itself (autoResume): the start
		// this asked for is under way.
		a.outcome = StartOutcome::Accepted;
	} else if (status == 409 && a.code == "runtime_missing") {
		a.outcome = StartOutcome::RuntimeMissing;
	} else if (status >= 400 && status < 500) {
		a.outcome = StartOutcome::Refused;
	} else {
		a.outcome = StartOutcome::Retry;
	}
	return a;
}

GuardView parseGuard(std::string_view jsonText)
{
	GuardView g;
	const json o = parseObject(jsonText);
	if (!o.is_object()) {
		return g;
	}
	const auto facts = o.find("facts");
	if (facts != o.end() && facts->is_object()) {
		g.haveFacts = true;
		const std::string vendor = text(*facts, "gpuVendor", 16);
		g.vendor = vendor == "nvidia" ? GpuVendorId::Nvidia
			   : vendor == "amd"  ? GpuVendorId::Amd
			   : vendor == "intel" ? GpuVendorId::Intel
					       : GpuVendorId::Unknown;
		g.gpuName = text(*facts, "gpuName", 256);
	}
	const auto findings = o.find("findings");
	if (findings != o.end() && findings->is_array()) {
		for (const json &f : *findings) {
			if (!f.is_object()) {
				continue;
			}
			const std::string id = text(f, "id", 64);
			if (id == "gpu_saturated" || id == "vram_pressure") {
				g.atLimit = true;
			}
		}
	}
	return g;
}

Gate gate(const InstallInfo &install, const GuardView &guard)
{
	Gate g;
	g.atLimit = guard.atLimit;
	if (!install.found) {
		g.reason = kTextInstall;
		g.installLink = true;
		return g;
	}
	bool supported = false;
	if (!guard.haveFacts) {
		supported = install.nvidia || install.amd || install.intel;
	} else {
		switch (guard.vendor) {
		case GpuVendorId::Nvidia: {
			std::string name = guard.gpuName;
			std::transform(name.begin(), name.end(), name.begin(),
				       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
			supported = install.nvidia && name.find("RTX") != std::string::npos;
			break;
		}
		case GpuVendorId::Amd:
		case GpuVendorId::Intel:
			supported = install.amd || install.intel;
			break;
		case GpuVendorId::Unknown:
			supported = false;
			break;
		}
	}
	if (!supported) {
		g.reason = kTextUnsupportedGpu;
		return g;
	}
	g.available = true;
	return g;
}

} // namespace cf::veyra
