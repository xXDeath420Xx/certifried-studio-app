#include "tray/tray-rules.hpp"

#include <set>

namespace cf {

namespace {

using json = nlohmann::json;

bool validId(const std::string &id)
{
	if (id.empty() || id.size() > 64) {
		return false;
	}
	for (char c : id) {
		const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
				c == '_' || c == '-';
		if (!ok) {
			return false;
		}
	}
	return true;
}

bool validLabel(const std::string &label)
{
	if (label.empty() || label.size() > 200) {
		return false;
	}
	for (unsigned char c : label) {
		if (c < 0x20 || c == 0x7f) {
			return false;
		}
	}
	return true;
}

} // namespace

bool isStudioQuitItem(const TrayItem &item)
{
	const auto first = item.label.find_first_not_of(' ');
	if (first == std::string::npos) {
		return false;
	}
	const auto last = item.label.find_last_not_of(' ');
	return item.label.compare(first, last - first + 1, "Quit") == 0;
}

std::string parseTraySet(const json &params, std::vector<TrayItem> &out)
{
	if (!params.is_object()) {
		return "tray.set needs {items:[...]}";
	}
	const auto list = params.find("items");
	if (list == params.end() || !list->is_array()) {
		return "tray.set needs {items:[...]}";
	}
	if (list->size() > kMaxTrayItems) {
		return "too many tray items";
	}
	std::vector<TrayItem> items;
	std::set<std::string> ids;
	for (const json &entry : *list) {
		if (!entry.is_object()) {
			return "a tray item is not an object";
		}
		const auto id = entry.find("id");
		const auto label = entry.find("label");
		const auto enabled = entry.find("enabled");
		if (id == entry.end() || !id->is_string() || !validId(id->get<std::string>())) {
			return "a tray item id is not [A-Za-z0-9_-]";
		}
		if (!ids.insert(id->get<std::string>()).second) {
			return "a tray item id is used twice";
		}
		if (label == entry.end() || !label->is_string() || !validLabel(label->get<std::string>())) {
			return "a tray item label is empty, too long or has control characters";
		}
		if (enabled != entry.end() && !enabled->is_null() && !enabled->is_boolean()) {
			return "a tray item's enabled is not true or false";
		}
		TrayItem item{id->get<std::string>(), label->get<std::string>(),
			      enabled == entry.end() || enabled->is_null() || enabled->get<bool>()};
		if (!isStudioQuitItem(item)) { // ruling R9: the app's own Exit quits
			items.push_back(std::move(item));
		}
	}
	out = std::move(items);
	return std::string();
}

} // namespace cf
