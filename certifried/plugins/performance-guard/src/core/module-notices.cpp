#include "module-notices.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <set>
#include <string_view>
#include <unordered_map>

namespace cf::guard {

namespace {

using json = nlohmann::json;

// A string member of a JSON object, or nullptr (missing, or not a string).
const std::string *stringField(const json &o, const char *key)
{
	if (!o.is_object()) {
		return nullptr;
	}
	auto it = o.find(key);
	if (it == o.end() || !it->is_string()) {
		return nullptr;
	}
	return &it->get_ref<const std::string &>();
}

const json *arrayField(const json &o, const char *key)
{
	if (!o.is_object()) {
		return nullptr;
	}
	auto it = o.find(key);
	return (it != o.end() && it->is_array()) ? &*it : nullptr;
}

bool usableId(const std::string &id)
{
	return !id.empty() && id.size() <= kTypeIdMaxBytes;
}

// Parses without exceptions; anything that is not JSON reads as "discarded".
json parseCapped(const std::string &text, size_t maxBytes)
{
	if (text.empty() || text.size() > maxBytes) {
		return json(json::value_t::discarded);
	}
	return json::parse(text, nullptr, false);
}

// Control characters (a newline would split a log line or the notice) become spaces; a long name is cut on a UTF-8
// boundary and marked with "...".
std::string cleanName(const std::string &raw)
{
	std::string s = raw;
	for (char &c : s) {
		const auto b = static_cast<unsigned char>(c);
		if (b < 0x20 || b == 0x7f) {
			c = ' ';
		}
	}
	if (s.size() <= kNoticeNameMaxBytes) {
		return s;
	}
	size_t cut = kNoticeNameMaxBytes;
	while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) {
		cut--;
	}
	return s.substr(0, cut) + "...";
}

// One scene's type ids, in order of first use, without duplicates.
class IdList {
public:
	explicit IdList(std::vector<std::string> &out) : out_(out) {}
	void add(const json &source)
	{
		addString(stringField(source, "id"));
		addString(stringField(source, "versioned_id"));
	}
	void addFilters(const json &source)
	{
		if (const json *filters = arrayField(source, "filters")) {
			for (const json &f : *filters) {
				add(f);
			}
		}
	}

private:
	void addString(const std::string *id)
	{
		if (id && usableId(*id) && seen_.insert(*id).second) {
			out_.push_back(*id);
		}
	}
	std::vector<std::string> &out_;
	std::set<std::string> seen_;
};

// The collection's sources and groups, findable by uuid and by name (the first of each wins, as obs_get_source_by_*).
class Collection {
public:
	void add(const json &entry)
	{
		if (!entry.is_object()) {
			return;
		}
		if (const std::string *uuid = stringField(entry, "uuid"); uuid && !uuid->empty()) {
			byUuid_.emplace(*uuid, &entry);
		}
		if (const std::string *name = stringField(entry, "name")) {
			byName_.emplace(*name, &entry);
		}
	}
	// libobs scene_load_item: the source by "source_uuid", falling back to "name" when the uuid is not set or not
	// found. Items marked "group_item_backup" (copies of a group's items kept for old versions) are not items.
	const json *itemSource(const json &item) const
	{
		if (!item.is_object()) {
			return nullptr;
		}
		auto backup = item.find("group_item_backup");
		if (backup != item.end() && backup->is_boolean() && backup->get<bool>()) {
			return nullptr;
		}
		if (const std::string *uuid = stringField(item, "source_uuid"); uuid && !uuid->empty()) {
			auto it = byUuid_.find(*uuid);
			if (it != byUuid_.end()) {
				return it->second;
			}
		}
		if (const std::string *name = stringField(item, "name")) {
			auto it = byName_.find(*name);
			if (it != byName_.end()) {
				return it->second;
			}
		}
		return nullptr;
	}

private:
	std::unordered_map<std::string, const json *> byUuid_;
	std::unordered_map<std::string, const json *> byName_;
};

bool hasId(const json &source, std::string_view id)
{
	const std::string *s = stringField(source, "id");
	return s && *s == id;
}

const json *sceneItems(const json &source)
{
	if (!source.is_object()) {
		return nullptr;
	}
	auto settings = source.find("settings");
	return settings == source.end() ? nullptr : arrayField(*settings, "items");
}

} // namespace

std::vector<DisabledModule> disabledModules(const std::string &modulesJson)
{
	std::vector<DisabledModule> out;
	const json doc = parseCapped(modulesJson, kModulesJsonMaxBytes);
	if (doc.is_discarded() || !doc.is_array()) {
		return out;
	}
	size_t read = 0;
	for (const json &entry : doc) {
		if (read++ >= kModulesMax) {
			break;
		}
		if (!entry.is_object()) {
			continue;
		}
		auto enabled = entry.find("enabled");
		if (enabled == entry.end() || !enabled->is_boolean() || enabled->get<bool>()) {
			continue;
		}
		DisabledModule m;
		if (const std::string *display = stringField(entry, "display_name"); display && !display->empty()) {
			m.name = *display;
		} else if (const std::string *file = stringField(entry, "module_name"); file && !file->empty()) {
			m.name = *file;
		} else {
			continue;
		}
		if (const json *sources = arrayField(entry, "sources")) {
			size_t ids = 0;
			for (const json &id : *sources) {
				if (ids++ >= kSourceIdsPerModuleMax) {
					break;
				}
				if (id.is_string() && usableId(id.get_ref<const std::string &>())) {
					m.sourceIds.push_back(id.get<std::string>());
				}
			}
		}
		out.push_back(std::move(m));
	}
	return out;
}

std::vector<SceneUse> sceneUses(const std::string &collectionJson)
{
	std::vector<SceneUse> out;
	const json doc = parseCapped(collectionJson, kCollectionJsonMaxBytes);
	if (doc.is_discarded() || !doc.is_object()) {
		return out;
	}
	const json *sources = arrayField(doc, "sources");
	if (!sources) {
		return out;
	}
	const json *groups = arrayField(doc, "groups");

	Collection all;
	size_t entries = 0;
	for (const json *list : {sources, groups}) {
		if (!list) {
			continue;
		}
		for (const json &entry : *list) {
			if (entries++ >= kCollectionSourcesMax) {
				break;
			}
			all.add(entry);
		}
	}

	size_t itemsLeft = kSceneItemsMax;
	size_t scenesRead = 0;
	for (const json &scene : *sources) {
		if (scenesRead++ >= kCollectionSourcesMax) {
			break;
		}
		const std::string *name = stringField(scene, "name");
		if (!name || !hasId(scene, "scene")) {
			continue;
		}
		SceneUse use{*name, {}};
		IdList ids(use.typeIds);
		ids.addFilters(scene);
		if (const json *items = sceneItems(scene)) {
			for (const json &item : *items) {
				if (itemsLeft == 0) {
					break;
				}
				itemsLeft--;
				const json *src = all.itemSource(item);
				if (!src || hasId(*src, "scene")) {
					continue; // gone, or a scene shown inside this one (it has its own notices)
				}
				ids.add(*src);
				ids.addFilters(*src);
				if (!hasId(*src, "group")) {
					continue;
				}
				if (const json *children = sceneItems(*src)) {
					for (const json &child : *children) {
						if (itemsLeft == 0) {
							break;
						}
						itemsLeft--;
						const json *c = all.itemSource(child);
						if (!c || hasId(*c, "scene") || hasId(*c, "group")) {
							continue;
						}
						ids.add(*c);
						ids.addFilters(*c);
					}
				}
			}
		}
		out.push_back(std::move(use));
	}
	return out;
}

std::string disabledModuleNotice(const std::string &scene, const std::string &module)
{
	return "Scene '" + cleanName(scene) + "' uses " + cleanName(module) +
	       ", which is turned off. Turn it back on in Tools \xE2\x86\x92 Plugin Manager.";
}

std::vector<std::string> disabledModuleNotices(const std::vector<SceneUse> &scenes,
					       const std::vector<DisabledModule> &modules,
					       const std::function<bool(const std::string &typeId)> &isRegistered)
{
	std::vector<std::string> out;
	std::unordered_map<std::string, size_t> owner; // type id -> the first turned-off module that registered it
	for (size_t i = 0; i < modules.size(); i++) {
		for (const std::string &id : modules[i].sourceIds) {
			owner.emplace(id, i);
		}
	}
	if (owner.empty()) {
		return out;
	}
	for (const SceneUse &scene : scenes) {
		std::set<size_t> named;
		for (const std::string &id : scene.typeIds) {
			auto it = owner.find(id);
			if (it == owner.end() || named.count(it->second) || (isRegistered && isRegistered(id))) {
				continue;
			}
			named.insert(it->second);
			out.push_back(disabledModuleNotice(scene.scene, modules[it->second].name));
			if (out.size() >= kNoticesMax) {
				return out;
			}
		}
	}
	return out;
}

std::string disabledModuleNoticeText(const std::vector<std::string> &notices)
{
	std::string text;
	for (size_t i = 0; i < notices.size() && i < kNoticeLinesShown; i++) {
		text += (i ? "\n" : "") + notices[i];
	}
	if (notices.size() > kNoticeLinesShown) {
		text += "\nAnd " + std::to_string(notices.size() - kNoticeLinesShown) +
			" more in this scene collection.";
	}
	return text;
}

std::wstring pluginManagerModulesFile(const std::wstring &defaultLocation, const std::wstring &configuredLocation,
				      bool configuredExists, bool portable)
{
	std::wstring base = (!portable && configuredExists && !configuredLocation.empty()) ? configuredLocation
											   : defaultLocation;
	while (!base.empty() && (base.back() == L'\\' || base.back() == L'/')) {
		base.pop_back();
	}
	if (base.empty()) {
		return {};
	}
	return base + L"\\certifried-studio-app\\plugin_manager\\modules.json";
}

} // namespace cf::guard
