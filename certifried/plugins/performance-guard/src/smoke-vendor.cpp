#include "smoke-vendor.hpp"

#include "fix-rules.hpp"
#include "fixes.hpp"

#include <obs-module.h>
#include <obs-websocket-api.h>

#include <QCoreApplication>
#include <QMetaObject>
#include <QString>
#include <QtGlobal>
#include "smoke-gate.hpp" // certifried/shared (final review m9); last: it includes <windows.h>

namespace cf::guard {

namespace {

struct Vendor {
	std::shared_ptr<GuardSmokeState> state;
};

Vendor *g_vendor = nullptr; // never freed: obs-websocket may call until it unloads

void onState(obs_data_t *, obs_data_t *response, void *priv)
{
	try {
		auto *v = static_cast<Vendor *>(priv);
		const bool busy = outputsBusyNow();
		obs_data_set_bool(response, "streaming", obs_frontend_streaming_active());
		obs_data_set_bool(response, "recording", obs_frontend_recording_active());
		obs_data_set_bool(response, "busy", busy);
		OBSDataArrayAutoRelease fixes = obs_data_array_create();
		std::lock_guard<std::mutex> lock(v->state->mutex);
		obs_data_set_bool(response, "dock", v->state->dock);
		obs_data_set_int(response, "samples", static_cast<long long>(v->state->samples));
		for (FixId fix : kAllFixes) {
			std::string button = "hidden";
			for (const auto &b : v->state->buttons) {
				if (b.first == fixId(fix)) {
					button = b.second;
				}
			}
			OBSDataAutoRelease o = obs_data_create();
			obs_data_set_string(o, "id", fixId(fix));
			obs_data_set_bool(o, "liveSafe", isLiveSafe(fix));
			obs_data_set_bool(o, "canApply", canApply(fix, busy));
			obs_data_set_string(o, "button", button.c_str());
			obs_data_array_push_back(fixes, o);
		}
		obs_data_set_array(response, "fixes", fixes);
	} catch (...) {
	}
}

void onLatest(obs_data_t *, obs_data_t *response, void *)
{
	try {
		calldata_t cd;
		calldata_init(&cd);
		const bool found = proc_handler_call(obs_get_proc_handler(), "performance_guard_latest", &cd);
		const char *json = found ? calldata_string(&cd, "json") : nullptr;
		obs_data_set_bool(response, "found", found);
		obs_data_set_string(response, "json", json ? json : "");
		calldata_free(&cd);
	} catch (...) {
	}
}

// The two G01 procs, called on the UI thread as the guard calls them.
void runFrontendProbe(std::shared_ptr<GuardSmokeState> state, bool reset)
{
	GuardSmokeState::Probe p;
	p.resetAsked = reset;
	proc_handler_t *ph = obs_get_proc_handler();
	calldata_t cd;
	calldata_init(&cd);
	p.found = ph && proc_handler_call(ph, "certifried_frontend_busy", &cd);
	p.frontendBusy = p.found && calldata_bool(&cd, "busy");
	calldata_free(&cd);
	p.busyRule = outputsBusyForReset();
	if (reset) {
		calldata_init(&cd);
		p.resetFound = ph && proc_handler_call(ph, "certifried_reset_outputs", &cd);
		p.resetDone = p.resetFound && calldata_bool(&cd, "done");
		calldata_free(&cd);
	}
	p.done = true;
	std::lock_guard<std::mutex> lock(state->mutex);
	state->probe = p;
}

void onFrontendProbe(obs_data_t *request, obs_data_t *response, void *priv)
{
	try {
		auto *v = static_cast<Vendor *>(priv);
		const bool reset = request && obs_data_get_bool(request, "reset");
		{
			std::lock_guard<std::mutex> lock(v->state->mutex);
			v->state->probe = GuardSmokeState::Probe{};
		}
		auto state = v->state;
		const bool started = qApp && QMetaObject::invokeMethod(
						     qApp,
						     [state, reset]() {
							     try {
								     runFrontendProbe(state, reset);
							     } catch (...) {
							     }
						     },
						     Qt::QueuedConnection);
		obs_data_set_bool(response, "started", started);
	} catch (...) {
	}
}

void onFrontendProbeResult(obs_data_t *, obs_data_t *response, void *priv)
{
	try {
		auto *v = static_cast<Vendor *>(priv);
		std::lock_guard<std::mutex> lock(v->state->mutex);
		const GuardSmokeState::Probe &p = v->state->probe;
		obs_data_set_bool(response, "done", p.done);
		obs_data_set_bool(response, "found", p.found);
		obs_data_set_bool(response, "frontendBusy", p.frontendBusy);
		obs_data_set_bool(response, "busyRule", p.busyRule);
		obs_data_set_bool(response, "resetAsked", p.resetAsked);
		obs_data_set_bool(response, "resetFound", p.resetFound);
		obs_data_set_bool(response, "resetDone", p.resetDone);
	} catch (...) {
	}
}

void onElevation(obs_data_t *, obs_data_t *response, void *priv)
{
	try {
		auto *v = static_cast<Vendor *>(priv);
		std::lock_guard<std::mutex> lock(v->state->mutex);
		const GuardSmokeState::Elevation &e = v->state->elevation;
		obs_data_set_bool(response, "elevated", e.elevated);
		obs_data_set_string(response, "gpuPriority", e.gpuPriority.c_str());
		obs_data_set_bool(response, "renderLagSeen", e.renderLagSeen);
		obs_data_set_bool(response, "offer", e.offer);
		obs_data_set_int(response, "thirdPartyPlugins", static_cast<long long>(e.thirdPartyPlugins));
		obs_data_set_int(response, "crashFlagged", static_cast<long long>(e.crashFlagged));
		OBSDataArrayAutoRelease files = obs_data_array_create();
		for (const std::string &file : e.thirdPartyFiles) {
			OBSDataAutoRelease o = obs_data_create();
			obs_data_set_string(o, "file", file.c_str());
			obs_data_array_push_back(files, o);
		}
		obs_data_set_array(response, "thirdParty", files);
	} catch (...) {
	}
}

} // namespace

bool smokeMode()
{
	return cf::smokeAllowed(); // final review m9: CF_SMOKE=1 and the test copy's marker file (smoke-gate.hpp)
}

void registerGuardSmokeVendor(std::shared_ptr<GuardSmokeState> state)
{
	if (!smokeMode() || g_vendor || !state) {
		return;
	}
	obs_websocket_vendor vendor = obs_websocket_register_vendor("certifried-guard-smoke");
	if (!vendor) {
		blog(LOG_WARNING, "[performance-guard] smoke: the obs-websocket vendor could not be registered");
		return;
	}
	g_vendor = new Vendor{std::move(state)};
	const bool ok = obs_websocket_vendor_register_request(vendor, "state", onState, g_vendor) &&
			obs_websocket_vendor_register_request(vendor, "latest", onLatest, g_vendor) &&
			obs_websocket_vendor_register_request(vendor, "frontend-probe", onFrontendProbe, g_vendor) &&
			obs_websocket_vendor_register_request(vendor, "frontend-probe-result", onFrontendProbeResult,
							      g_vendor) &&
			obs_websocket_vendor_register_request(vendor, "elevation", onElevation, g_vendor);
	blog(ok ? LOG_INFO : LOG_WARNING, "[performance-guard] smoke: vendor certifried-guard-smoke %s (CF_SMOKE=1)",
	     ok ? "registered" : "could not register its requests");
}

} // namespace cf::guard
