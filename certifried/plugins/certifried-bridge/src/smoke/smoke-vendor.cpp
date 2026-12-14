#include "smoke/smoke-vendor.hpp"

#include <obs-module.h>
#include <obs-websocket-api.h>

#include <QByteArray>
#include <QRandomGenerator>
#include <QtGlobal>

#include <cstring>
#include "smoke-gate.hpp" // certifried/shared (final review m9); last: it includes <windows.h>

namespace cf {

namespace {

struct Vendor {
	std::shared_ptr<DockSmokeState> state;
	SmokeActions actions;
};

Vendor *g_vendor = nullptr; // lives until the process ends: obs-websocket may call it until it unloads

void respond(obs_data_t *response, const nlohmann::json &j)
{
	obs_data_t *data = obs_data_create_from_json(j.dump().c_str());
	if (data) {
		obs_data_apply(response, data);
		obs_data_release(data);
	}
}

void onDock(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	nlohmann::json j;
	// obs_data keeps arrays of objects only: lists of strings go out as [{name}] / [{label}].
	nlohmann::json serverDocks = nlohmann::json::array();
	nlohmann::json trayLabels = nlohmann::json::array();
	{
		std::lock_guard<std::mutex> lock(v->state->mutex);
		for (const DockSmokeState::Server &d : v->state->serverDocks) {
			serverDocks.push_back({{"name", d.name}, {"loaded", d.loaded}, {"denied", d.denied}});
		}
		for (const std::string &label : v->state->trayLabels) {
			trayLabels.push_back({{"label", label}});
		}
		j = {{"studioDock", v->state->studioDock}, {"visible", v->state->visible},
		     {"loaded", v->state->loaded},         {"pageTitle", v->state->pageTitle},
		     {"status", v->state->status},         {"probeRuns", v->state->probeRuns},
		     {"urlEvents", v->state->urlEvents},   {"titleEvents", v->state->titleEvents},
		     {"browser", v->state->browser},       {"serverDocks", serverDocks},
		     {"trayLabels", trayLabels},           {"trayPlace", v->state->trayPlace}};
	}
	respond(response, j);
}

void onProbe(obs_data_t *request, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	const bool startHelper = request && obs_data_get_bool(request, "helper");
	bool loaded = false;
	{
		// Cleared here, before the run is handed over, so that probe-result never shows an earlier run's answer.
		std::lock_guard<std::mutex> lock(v->state->mutex);
		loaded = v->state->loaded;
		if (loaded) {
			v->state->probe = nullptr;
			v->state->probeRuns++;
		}
	}
	if (loaded && v->actions.runProbe) {
		v->actions.runProbe(startHelper);
	}
	respond(response, nlohmann::json{{"started", loaded}});
}

void onProbeResult(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	nlohmann::json j;
	{
		std::lock_guard<std::mutex> lock(v->state->mutex);
		j = {{"done", !v->state->probe.is_null()}, {"result", v->state->probe}};
	}
	respond(response, j);
}

void onDocksSet(obs_data_t *request, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	const bool clear = request && obs_data_get_bool(request, "clear");
	if (v->actions.docksSet) {
		v->actions.docksSet(testDocksSetParams(clear));
	}
	respond(response, nlohmann::json{{"started", !!v->actions.docksSet}});
}

void onDocksSetLocal(obs_data_t *request, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	const long long port = request ? obs_data_get_int(request, "port") : 0;
	const bool ok = port >= 1 && port <= 65535 && v->actions.docksSetLocal;
	if (ok) {
		v->actions.docksSetLocal((int)port);
	}
	respond(response, nlohmann::json{{"started", ok}, {"key", smokeLocalDockKey()}});
}

void onReadShortcut(obs_data_t *request, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	const char *path = request ? obs_data_get_string(request, "path") : nullptr;
	const bool ok = path && *path && v->actions.readShortcut;
	if (ok) {
		{
			std::lock_guard<std::mutex> lock(v->state->mutex);
			v->state->shortcut = nullptr;
		}
		v->actions.readShortcut(path);
	}
	respond(response, nlohmann::json{{"started", ok}});
}

void onReadShortcutResult(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	nlohmann::json j;
	{
		std::lock_guard<std::mutex> lock(v->state->mutex);
		j = {{"done", !v->state->shortcut.is_null()}, {"reply", v->state->shortcut}};
	}
	respond(response, j);
}

void onLinks(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	int delivered = 0;
	{
		std::lock_guard<std::mutex> lock(v->state->mutex);
		delivered = v->state->linksDelivered;
	}
	respond(response, nlohmann::json{{"delivered", delivered}});
}

void onMicStart(obs_data_t *request, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	const char *id = request ? obs_data_get_string(request, "deviceId") : nullptr;
	const bool ok = !!v->actions.micStart;
	if (ok) {
		v->actions.micStart(id ? id : "");
	}
	respond(response, nlohmann::json{{"started", ok}});
}

void onMicStop(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	const bool ok = !!v->actions.micStop;
	if (ok) {
		v->actions.micStop();
	}
	respond(response, nlohmann::json{{"started", ok}});
}

void onMic(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	nlohmann::json states = nlohmann::json::array();
	int frames = 0;
	{
		std::lock_guard<std::mutex> lock(v->state->mutex);
		frames = v->state->micFrames;
		for (const auto &s : v->state->micStates) {
			states.push_back({{"state", s.first}, {"reason", s.second}});
		}
	}
	respond(response, nlohmann::json{{"frames", frames}, {"states", states}});
}

// A sound name the smoke test may ask for: plain, so the address needs no encoding.
bool plainSoundName(const char *name)
{
	const std::size_t n = name ? std::strlen(name) : 0;
	if (n == 0 || n > 64) {
		return false;
	}
	for (std::size_t i = 0; i < n; ++i) {
		const char c = name[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
		      c == '_' || c == '-')) {
			return false;
		}
	}
	return std::strcmp(name, ".") != 0 && std::strcmp(name, "..") != 0;
}

void onSoundPlay(obs_data_t *request, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	const char *name = request ? obs_data_get_string(request, "name") : nullptr;
	const char *id = request ? obs_data_get_string(request, "id") : nullptr;
	const bool ok = !!v->actions.soundPlay && plainSoundName(name) && plainSoundName(id);
	if (ok) {
		v->actions.soundPlay(name, id);
	}
	respond(response, nlohmann::json{{"started", ok}});
}

void onSound(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	nlohmann::json events = nlohmann::json::array();
	{
		std::lock_guard<std::mutex> lock(v->state->mutex);
		for (const auto &e : v->state->soundEvents) {
			events.push_back({{"event", e.event}, {"id", e.id}, {"reason", e.reason}});
		}
	}
	const int decoded = v->actions.soundsDecoded ? v->actions.soundsDecoded() : 0;
	respond(response, nlohmann::json{{"decoded", decoded}, {"events", events}});
}

void onJob(obs_data_t *request, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	const long long pid = request ? obs_data_get_int(request, "pid") : 0;
	const bool ok = pid > 0 && pid <= 0xffffffffLL && v->actions.jobHolds;
	if (ok) {
		{
			std::lock_guard<std::mutex> lock(v->state->mutex);
			v->state->job = nullptr;
		}
		v->actions.jobHolds(static_cast<std::uint32_t>(pid));
	}
	respond(response, nlohmann::json{{"started", ok}});
}

void onJobResult(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	nlohmann::json j;
	{
		std::lock_guard<std::mutex> lock(v->state->mutex);
		j = v->state->job.is_object() ? v->state->job : nlohmann::json::object();
		j["done"] = v->state->job.is_object();
	}
	respond(response, j);
}

void onLaunch(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	const bool ok = !!v->actions.launch;
	if (ok) {
		{
			std::lock_guard<std::mutex> lock(v->state->mutex);
			v->state->launch = nullptr;
		}
		v->actions.launch();
	}
	respond(response, nlohmann::json{{"started", ok}});
}

void onLaunchResult(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	nlohmann::json j;
	{
		std::lock_guard<std::mutex> lock(v->state->mutex);
		j = {{"done", !v->state->launch.is_null()}, {"reply", v->state->launch}};
	}
	respond(response, j);
}

// Task 3.4: Help > Create diagnostics file, written to <config root>\diagnostics-smoke instead of the Desktop.
void onDiagnostics(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	const bool ok = !!v->actions.diagnostics;
	if (ok) {
		{
			std::lock_guard<std::mutex> lock(v->state->mutex);
			v->state->diagnostics = nullptr;
		}
		v->actions.diagnostics();
	}
	respond(response, nlohmann::json{{"started", ok}});
}

void onDiagnosticsResult(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	nlohmann::json j;
	{
		std::lock_guard<std::mutex> lock(v->state->mutex);
		j = {{"done", !v->state->diagnostics.is_null()}, {"result", v->state->diagnostics}};
	}
	respond(response, j);
}

void onSecrets(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
	nlohmann::json hashes = nlohmann::json::array();
	{
		std::lock_guard<std::mutex> lock(v->state->mutex);
		for (const std::string &h : v->state->secretHashes) {
			hashes.push_back({{"sha256", h}});
		}
	}
	respond(response, nlohmann::json{{"hashes", hashes}});
}

} // namespace

namespace {

std::string randomDockKey()
{
	QByteArray bytes(16, 0);
	QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(bytes.data()), 4);
	return "sbk_" + bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals).toStdString();
}

} // namespace

const std::string &smokeLocalDockKey()
{
	static const std::string key = randomDockKey();
	return key;
}

const std::string &smokeHiddenDockKey()
{
	static const std::string key = randomDockKey();
	return key;
}

nlohmann::json testDocksSetLocalParams(int port)
{
	const std::string base = "http://127.0.0.1:" + std::to_string(port) + "/stream/bot/dock/";
	return nlohmann::json{{"docks", nlohmann::json::array({{{"id", "activity"},
								{"title", "CertiFried Activity"},
								{"url", base + "activity?key=" + smokeLocalDockKey()}},
							       {{"id", "chat"},
								{"title", "CertiFried Chat"},
								{"url", base + "chat?key=" + smokeLocalDockKey()}}})}};
}

nlohmann::json testDocksSetParams(bool clear)
{
	nlohmann::json docks = nlohmann::json::array();
	if (!clear) {
		// Made-up keys on the real site's dock pages: the shape Studio sends. Never opened (the docks stay hidden).
		const std::string &key = smokeHiddenDockKey();
		docks.push_back({{"id", "activity"},
				 {"title", "CertiFried Activity"},
				 {"url", "https://certifriedmultitool.com/stream/bot/dock/activity?key=" + key}});
		docks.push_back({{"id", "chat"},
				 {"title", "CertiFried Chat"},
				 {"url", "https://certifriedmultitool.com/stream/bot/dock/chat?key=" + key}});
	}
	return nlohmann::json{{"docks", docks}};
}

bool smokeMode()
{
	return smokeAllowed(); // final review m9: CF_SMOKE=1 and the test copy's marker file (smoke-gate.hpp)
}

void registerSmokeVendor(std::shared_ptr<DockSmokeState> state, SmokeActions actions)
{
	if (!smokeMode() || g_vendor || !state) {
		return;
	}
	obs_websocket_vendor vendor = obs_websocket_register_vendor("certifried-smoke");
	if (!vendor) {
		blog(LOG_WARNING, "[certifried-bridge] smoke: the obs-websocket vendor could not be registered");
		return;
	}
	g_vendor = new Vendor{std::move(state), std::move(actions)};
	const bool ok =
		obs_websocket_vendor_register_request(vendor, "dock", onDock, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "probe", onProbe, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "probe-result", onProbeResult, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "docks-set", onDocksSet, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "docks-set-local", onDocksSetLocal, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "read-shortcut", onReadShortcut, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "read-shortcut-result", onReadShortcutResult, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "links", onLinks, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "mic-start", onMicStart, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "mic-stop", onMicStop, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "mic", onMic, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "sound-play", onSoundPlay, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "sound", onSound, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "secrets", onSecrets, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "job", onJob, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "job-result", onJobResult, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "launch", onLaunch, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "launch-result", onLaunchResult, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "diagnostics", onDiagnostics, g_vendor) &&
		obs_websocket_vendor_register_request(vendor, "diagnostics-result", onDiagnosticsResult, g_vendor);
	blog(ok ? LOG_INFO : LOG_WARNING, "[certifried-bridge] smoke: vendor certifried-smoke %s (CF_SMOKE=1)",
	     ok ? "registered" : "could not register its requests");
}

} // namespace cf
