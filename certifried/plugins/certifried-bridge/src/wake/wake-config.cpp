#include "wake/wake-config.hpp"

#include "firstrun/import-files.hpp"
#include "services/ws-config.hpp"

#include <initializer_list>
#include <mutex>

namespace cf {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

bool isSpace(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

std::string trimmed(const std::string &s)
{
	std::size_t begin = 0;
	std::size_t end = s.size();
	while (begin < end && isSpace(s[begin])) {
		++begin;
	}
	while (end > begin && isSpace(s[end - 1])) {
		--end;
	}
	return s.substr(begin, end - begin);
}

// settings[a][b]... when every step is an object; nullptr otherwise.
const json *at(const json &settings, std::initializer_list<const char *> path)
{
	const json *node = &settings;
	for (const char *key : path) {
		if (!node->is_object()) {
			return nullptr;
		}
		const auto it = node->find(key);
		if (it == node->end()) {
			return nullptr;
		}
		node = &*it;
	}
	return node;
}

} // namespace

std::string wakeEndpointFromSource(const std::string &sourceKind, const json &settings)
{
	if (sourceKind != "wasapi_input_capture") {
		return kWakeDefaultEndpoint;
	}
	const json *id = at(settings, {"device_id"});
	if (!id || !id->is_string() || id->get_ref<const std::string &>().empty()) {
		return kWakeDefaultEndpoint;
	}
	// OBS's "Default" for an input source is Windows' default communications device (win-wasapi.cpp InitDevice).
	if (id->get_ref<const std::string &>() == "default") {
		return kWakeCommunicationsEndpoint;
	}
	return id->get<std::string>();
}

std::string wakeLeadWord(const json &engineSettings)
{
	const json *lead = at(engineSettings, {"voice", "pc", "leadWord"});
	if (!lead || !lead->is_string()) {
		return kWakeDefaultLeadWord;
	}
	std::string word = trimmed(lead->get<std::string>());
	return word.empty() ? std::string(kWakeDefaultLeadWord) : word;
}

std::string wakeVoiceInput(const json &engineSettings)
{
	const json *input = at(engineSettings, {"voice", "inputDeviceId"});
	return input && input->is_string() ? input->get<std::string>() : std::string();
}

json readEngineSettings(const fs::path &settingsFile)
{
	try {
		const auto text = firstrun::readFileCapped(settingsFile, kEngineSettingsMaxBytes);
		if (!text) {
			return json::object();
		}
		json parsed = json::parse(*text, nullptr, false);
		return parsed.is_object() ? parsed : json::object();
	} catch (...) {
		return json::object();
	}
}

std::string readWakeLeadWord(const fs::path &settingsFile)
{
	return wakeLeadWord(readEngineSettings(settingsFile));
}

json makeWakeJson(const std::string &leadWord, const std::string &endpointId, const std::string &deviceName)
{
	return json{{"version", 1}, {"leadWord", leadWord}, {"endpointId", endpointId}, {"deviceName", deviceName}};
}

bool writeWakeJsonAtomic(const fs::path &file, const json &j)
{
	// writeFileAtomically's temporary file has a fixed name next to the file: one writer at a time.
	static std::mutex writing;
	try {
		// Strings that are not valid UTF-8 (a source name never should be) are replaced, never thrown on.
		const std::string bytes = j.dump(2, ' ', false, json::error_handler_t::replace) + "\n";
		std::lock_guard<std::mutex> lock(writing);
		return writeFileAtomically(file, bytes);
	} catch (...) {
		return false;
	}
}

fs::path wakeExePath(const fs::path &appDir)
{
	fs::path exe = appDir / cf_wake_names::kListenerInApp;
	exe.make_preferred();
	return exe;
}

std::wstring wakeRunCommand(const fs::path &appDir)
{
	return L"\"" + wakeExePath(appDir).wstring() + L"\"";
}

} // namespace cf
