#include "smoke/smoke-vendor.hpp"

#include <obs-module.h>
#include <obs-websocket-api.h>

#include <QtGlobal>

namespace cf {

namespace {

struct Vendor {
	std::shared_ptr<DockSmokeState> state;
	std::function<void()> runProbe;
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
	{
		std::lock_guard<std::mutex> lock(v->state->mutex);
		j = {{"studioDock", v->state->studioDock}, {"visible", v->state->visible},
		     {"loaded", v->state->loaded},         {"pageTitle", v->state->pageTitle},
		     {"status", v->state->status},         {"probeRuns", v->state->probeRuns}};
	}
	respond(response, j);
}

void onProbe(obs_data_t *, obs_data_t *response, void *priv)
{
	auto *v = static_cast<Vendor *>(priv);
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
	if (loaded && v->runProbe) {
		v->runProbe();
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

} // namespace

bool smokeMode()
{
	return qEnvironmentVariable("CF_SMOKE") == QStringLiteral("1");
}

void registerSmokeVendor(std::shared_ptr<DockSmokeState> state, std::function<void()> runProbe)
{
	if (!smokeMode() || g_vendor || !state) {
		return;
	}
	obs_websocket_vendor vendor = obs_websocket_register_vendor("certifried-smoke");
	if (!vendor) {
		blog(LOG_WARNING, "[certifried-bridge] smoke: the obs-websocket vendor could not be registered");
		return;
	}
	g_vendor = new Vendor{std::move(state), std::move(runProbe)};
	const bool ok = obs_websocket_vendor_register_request(vendor, "dock", onDock, g_vendor) &&
			obs_websocket_vendor_register_request(vendor, "probe", onProbe, g_vendor) &&
			obs_websocket_vendor_register_request(vendor, "probe-result", onProbeResult, g_vendor);
	blog(ok ? LOG_INFO : LOG_WARNING, "[certifried-bridge] smoke: vendor certifried-smoke %s (CF_SMOKE=1)",
	     ok ? "registered" : "could not register its requests");
}

} // namespace cf
