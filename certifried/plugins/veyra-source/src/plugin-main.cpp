// veyra-source (Task 5.4): the "Veyra (enhanced capture)" source (veyra-source.hpp). With CF_SMOKE=1 only, the
// obs-websocket vendor "certifried-veyra-smoke" answers "state": {adapterLow, adapterHigh, sources: [{name, width,
// height, framesCopied, opens, openObjects, display, verdict, text}]} for tests/smoke/smoke.mjs.

#include "veyra-source.hpp"

#include <obs-module.h>
#include <obs-websocket-api.h>
#include <obs.hpp>

#include <cstdlib>
#include <string>
#include "smoke-gate.hpp" // certifried/shared (final review m9); last: it includes <windows.h>

OBS_DECLARE_MODULE()

MODULE_EXPORT const char *obs_module_name(void)
{
	return "CertiFried Veyra source";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Shows headless Veyra's enhanced capture through shared GPU textures";
}

namespace {

bool smokeMode()
{
	return cf::smokeAllowed(); // final review m9: CF_SMOKE=1 and the test copy's marker file (smoke-gate.hpp)
}

void onSmokeState(obs_data_t *, obs_data_t *response, void *)
{
	try {
		uint32_t low = 0;
		int32_t high = 0;
		cf::veyra::smokeAdapter(low, high);
		obs_data_set_int(response, "adapterLow", low);
		obs_data_set_int(response, "adapterHigh", high);
		OBSDataArrayAutoRelease list = obs_data_array_create();
		for (const auto &s : cf::veyra::smokeSources()) {
			OBSDataAutoRelease o = obs_data_create();
			obs_data_set_string(o, "name", s.name.c_str());
			obs_data_set_int(o, "width", s.width);
			obs_data_set_int(o, "height", s.height);
			obs_data_set_int(o, "framesCopied", static_cast<long long>(s.framesCopied));
			obs_data_set_int(o, "opens", static_cast<long long>(s.opens));
			obs_data_set_int(o, "openObjects", s.openObjects);
			obs_data_set_string(o, "display", s.display.c_str());
			obs_data_set_string(o, "verdict", s.verdict.c_str());
			obs_data_set_string(o, "text", s.text.c_str());
			obs_data_array_push_back(list, o);
		}
		obs_data_set_array(response, "sources", list);
	} catch (...) {
	}
}

} // namespace

bool obs_module_load(void)
{
	cf::veyra::registerVeyraSource();
	return true;
}

void obs_module_unload(void)
{
	cf::veyra::followAppUse(false);
}

void obs_module_post_load(void)
{
	cf::veyra::followAppUse(true); // every module is loaded now, the bridge with its signal too
	if (!smokeMode()) {
		return;
	}
	obs_websocket_vendor vendor = obs_websocket_register_vendor("certifried-veyra-smoke");
	const bool ok = vendor && obs_websocket_vendor_register_request(vendor, "state", onSmokeState, nullptr);
	blog(ok ? LOG_INFO : LOG_WARNING, "[veyra-source] smoke: vendor certifried-veyra-smoke %s (CF_SMOKE=1)",
	     ok ? "registered" : "could not be registered");
}
