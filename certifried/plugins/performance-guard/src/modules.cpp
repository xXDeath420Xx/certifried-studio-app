#include "modules.hpp"

#include "module-notices.hpp"
#include "plugin-rules.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>

#include <shlobj.h>
#include <windows.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

namespace cf::guard {

namespace {

namespace fs = std::filesystem;

std::wstring roamingAppData()
{
	PWSTR roaming = nullptr;
	std::wstring out;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, nullptr, &roaming)) && roaming) {
		out = roaming;
	}
	CoTaskMemFree(roaming);
	return out;
}

bool samePath(const std::wstring &a, const std::wstring &b)
{
	const std::wstring na = normalizePath(a);
	const std::wstring nb = normalizePath(b);
	return !na.empty() && CompareStringOrdinal(na.c_str(), -1, nb.c_str(), -1, TRUE) == CSTR_EQUAL;
}

// Where OBS keeps modules.json (OBSApp.cpp, Locations/PluginManagerSettings): the default location is the app's config
// path, which is %APPDATA% unless OBS runs in portable mode ("../../config", relative to the exe folder); outside
// portable mode a configured folder that exists wins. OBS settles it once at start, so it is worked out once here too, at
// the first collection load (during OBSInit, while the working directory is still the exe folder), and made absolute.
fs::path resolveModulesFile()
{
	config_t *app = obs_frontend_get_app_config();
	if (!app) {
		return {};
	}
	const char *def = config_get_default_string(app, "Locations", "PluginManagerSettings");
	const char *cur = config_get_string(app, "Locations", "PluginManagerSettings");
	if (!def || !*def) {
		return {};
	}
	const std::wstring defaultLocation = fs::u8path(def).wstring();
	const std::wstring configured = (cur && *cur) ? fs::u8path(cur).wstring() : std::wstring();
	std::error_code ec;
	const bool configuredExists = !configured.empty() && fs::exists(configured, ec);
	const bool portable = !samePath(defaultLocation, roamingAppData());
	const fs::path file(pluginManagerModulesFile(defaultLocation, configured, configuredExists, portable));
	return file.empty() ? file : fs::absolute(file, ec);
}

const fs::path &modulesFile()
{
	static bool resolved = false; // UI thread only
	static fs::path file;
	if (!resolved) {
		resolved = true;
		file = resolveModulesFile();
	}
	return file;
}

enum class Read { Ok, Missing, Failed };

// The whole file when it is at most maxBytes.
Read readCapped(const fs::path &path, size_t maxBytes, std::string &out)
{
	std::error_code ec;
	if (!fs::exists(path, ec)) {
		return ec ? Read::Failed : Read::Missing;
	}
	const uintmax_t size = fs::file_size(path, ec);
	if (ec || size > maxBytes) {
		return Read::Failed;
	}
	std::ifstream in(path, std::ios::binary);
	if (!in) {
		return Read::Failed;
	}
	out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	return in.bad() ? Read::Failed : Read::Ok;
}

// The loaded sources, scenes and groups as one JSON object {"sources": [...]}, the shape sceneUses() reads.
std::string liveCollectionJson()
{
	obs_data_array_t *sources = obs_save_sources();
	if (!sources) {
		return {};
	}
	obs_data_t *root = obs_data_create();
	obs_data_set_array(root, "sources", sources);
	obs_data_array_release(sources);
	const char *json = obs_data_get_json(root);
	std::string out = json ? json : "";
	obs_data_release(root);
	return out;
}

} // namespace

std::string checkDisabledModules()
{
	const fs::path file = modulesFile();
	if (file.empty()) {
		return {};
	}
	std::string store;
	switch (readCapped(file, kModulesJsonMaxBytes, store)) {
	case Read::Missing:
		return {}; // the Plugin Manager has not saved yet: nothing is turned off
	case Read::Failed:
		blog(LOG_WARNING, "[performance-guard] the Plugin Manager's modules.json could not be read; no notice "
				  "about modules turned off for this scene collection");
		return {};
	case Read::Ok:
		break;
	}
	const std::vector<DisabledModule> modules = disabledModules(store);
	if (modules.empty()) {
		return {};
	}
	const std::string collection = liveCollectionJson();
	if (collection.size() > kCollectionJsonMaxBytes) {
		blog(LOG_WARNING,
		     "[performance-guard] the scene collection is too large to check for modules turned off");
		return {};
	}
	const std::vector<std::string> notices =
		disabledModuleNotices(sceneUses(collection), modules, [](const std::string &id) {
			// Registered right now: its module is still loaded (turned off this session, OBS not restarted).
			return obs_source_get_display_name(id.c_str()) != nullptr;
		});
	for (const std::string &n : notices) {
		blog(LOG_INFO, "[performance-guard] module notice: %s", n.c_str());
	}
	return disabledModuleNoticeText(notices);
}

} // namespace cf::guard
