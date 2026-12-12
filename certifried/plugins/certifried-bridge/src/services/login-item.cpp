#include "services/login-item.hpp"

#include "services/service-rules.hpp"
#include "services/win-text.hpp"

#include <obs-module.h>

namespace cf {

std::string setLoginItem(const std::wstring &runKey, const std::wstring &exe, bool open)
{
	std::wstring name, data;
	if (!toWide(kLoginItemName, name) || !toWide(loginCommand(toUtf8(exe)), data) || exe.empty()) {
		return "the app's path is not usable";
	}
	if (!open) {
		const LSTATUS st = RegDeleteKeyValueW(HKEY_CURRENT_USER, runKey.c_str(), name.c_str());
		return st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND
			       ? std::string()
			       : "Windows could not change the sign-in list (error " + std::to_string(st) + ")";
	}
	const LSTATUS st = RegSetKeyValueW(HKEY_CURRENT_USER, runKey.c_str(), name.c_str(), REG_SZ, data.c_str(),
					   static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)));
	return st == ERROR_SUCCESS ? std::string()
				   : "Windows could not change the sign-in list (error " + std::to_string(st) + ")";
}

void addLoginItemMethods(HostMethods &methods, std::wstring exe, std::wstring runKey)
{
	methods.add("app.setLoginItem", [exe, runKey](const nlohmann::json &params, Reply reply) {
		bool open = false;
		const std::string why = parseLoginItem(params, open);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		const std::string failed = setLoginItem(runKey, exe, open);
		if (!failed.empty()) {
			blog(LOG_WARNING, "[certifried-bridge] start with Windows: %s", failed.c_str());
			reply.fail("failed", failed);
			return;
		}
		blog(LOG_INFO, "[certifried-bridge] start with Windows: %s", open ? "on" : "off");
		reply.ok(nlohmann::json::object());
	});
}

} // namespace cf
