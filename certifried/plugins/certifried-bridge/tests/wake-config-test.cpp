// wake.json (wake-to-open Task 3): which Windows mic endpoint an OBS source means, the lead word from the engine's
// settings, the file's shape and its atomic write, and the listener's quoted Run command. Never touches the registry
// and never writes anywhere but a fresh folder under %TEMP%.

#include "check.hpp"
#include "wake/wake-config.hpp"

#include <nlohmann/json.hpp>

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using nlohmann::json;
namespace fs = std::filesystem;

namespace {

fs::path freshDir()
{
	wchar_t tmp[MAX_PATH + 1];
	const DWORD n = GetTempPathW(MAX_PATH + 1, tmp);
	fs::path dir =
		fs::path(std::wstring(tmp, n)) / (L"cf-wake-config-test-" + std::to_wstring(GetCurrentProcessId()) +
						  L"-" + std::to_wstring(GetTickCount64()));
	fs::remove_all(dir);
	fs::create_directories(dir);
	return dir;
}

std::string readAll(const fs::path &p)
{
	std::ifstream in(p, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeAll(const fs::path &p, const std::string &bytes)
{
	std::ofstream out(p, std::ios::binary | std::ios::trunc);
	out << bytes;
}

void endpoint_from_wasapi()
{
	CHECK(cf::wakeEndpointFromSource("wasapi_input_capture", json{{"device_id", "{0.0.1.00000000}.{abc}"}}) ==
	      "{0.0.1.00000000}.{abc}");
	// OBS's "Default" mic is Windows' default COMMUNICATIONS device (win-wasapi.cpp InitDevice, eCommunications), so
	// the listener is told so, and opens the same mic as Studio's voice (final review, Important 1).
	CHECK(cf::wakeEndpointFromSource("wasapi_input_capture", json{{"device_id", "default"}}) == "communications");
	CHECK(std::string(cf::kWakeCommunicationsEndpoint) == "communications");
	CHECK(std::string(cf::kWakeDefaultEndpoint) == "default");
	// Only OBS's exact "default" word; anything else is an endpoint id as given.
	CHECK(cf::wakeEndpointFromSource("wasapi_input_capture", json{{"device_id", "Default"}}) == "Default");
	CHECK(cf::wakeEndpointFromSource("wasapi_input_capture", json{{"device_id", "communications"}}) ==
	      "communications");
	CHECK(cf::wakeEndpointFromSource("dshow_input", json{{"device_id", "{0.0.1.00000000}.{abc}"}}) == "default");
	CHECK(cf::wakeEndpointFromSource("wasapi_input_capture", json::object()) == "default");
	CHECK(cf::wakeEndpointFromSource("wasapi_input_capture", json{{"device_id", 5}}) == "default");
	CHECK(cf::wakeEndpointFromSource("wasapi_input_capture", json{{"device_id", ""}}) == "default");
	CHECK(cf::wakeEndpointFromSource("wasapi_input_capture", json{{"device_id", nullptr}}) == "default");
	CHECK(cf::wakeEndpointFromSource("wasapi_input_capture", json::array()) == "default");
	CHECK(cf::wakeEndpointFromSource("wasapi_input_capture", json()) == "default");
	CHECK(cf::wakeEndpointFromSource("", json{{"device_id", "{0.0.1.00000000}.{abc}"}}) == "default");
}

void lead_word()
{
	CHECK(cf::wakeLeadWord(json{{"voice", {{"pc", {{"leadWord", "  jarvis "}}}}}}) == "jarvis");
	CHECK(cf::wakeLeadWord(json::object()) == "computer");
	CHECK(cf::wakeLeadWord(json{{"voice", {{"pc", {{"leadWord", 5}}}}}}) == "computer");
	CHECK(cf::wakeLeadWord(json{{"voice", {{"pc", {{"leadWord", "   "}}}}}}) == "computer");
	CHECK(cf::wakeLeadWord(json{{"voice", {{"pc", {{"leadWord", ""}}}}}}) == "computer");
	CHECK(cf::wakeLeadWord(json{{"voice", {{"pc", "computer"}}}}) == "computer");
	CHECK(cf::wakeLeadWord(json{{"voice", 1}}) == "computer");
	CHECK(cf::wakeLeadWord(json::array()) == "computer");
	CHECK(cf::wakeLeadWord(json()) == "computer");
	CHECK(cf::wakeLeadWord(json{{"voice", {{"pc", {{"leadWord", "\they studio\r\n"}}}}}}) == "hey studio");
}

void voice_input()
{
	CHECK(cf::wakeVoiceInput(json{{"voice", {{"inputDeviceId", "Base Mic"}}}}) == "Base Mic");
	CHECK(cf::wakeVoiceInput(json{{"voice", {{"inputDeviceId", "communications"}}}}) == "communications");
	CHECK(cf::wakeVoiceInput(json{{"voice", {{"inputDeviceId", 3}}}}).empty());
	CHECK(cf::wakeVoiceInput(json::object()).empty());
	CHECK(cf::wakeVoiceInput(json()).empty());
}

void engine_settings_file()
{
	const fs::path dir = freshDir();
	const fs::path file = dir / L"settings.json";
	// Missing: {} and "computer".
	CHECK(cf::readEngineSettings(file).is_object());
	CHECK(cf::readEngineSettings(file).empty());
	CHECK(cf::readWakeLeadWord(file) == "computer");
	// A real one (nested, as Studio writes it).
	writeAll(file, R"({"voice":{"inputDeviceId":"Base Mic","pc":{"enabled":true,"leadWord":" Friday "}}})");
	CHECK(cf::readWakeLeadWord(file) == "Friday");
	CHECK(cf::wakeVoiceInput(cf::readEngineSettings(file)) == "Base Mic");
	// Not JSON, or not an object: {} and "computer". Never throws.
	writeAll(file, "{not json");
	CHECK(cf::readEngineSettings(file).is_object());
	CHECK(cf::readWakeLeadWord(file) == "computer");
	writeAll(file, "[1,2]");
	CHECK(cf::readEngineSettings(file).is_object());
	CHECK(cf::readWakeLeadWord(file) == "computer");
	// Read only: the file is unchanged.
	CHECK(readAll(file) == "[1,2]");
	fs::remove_all(dir);
}

void wake_json_shape()
{
	const json j = cf::makeWakeJson("computer", "{0.0.1.00000000}.{abc}", "Microphone (USB Audio)");
	CHECK(j.is_object());
	CHECK(j.size() == 4);
	CHECK(j.contains("version") && j["version"].is_number_integer() && j["version"].get<int>() == 1);
	CHECK(j.contains("leadWord") && j["leadWord"] == "computer");
	CHECK(j.contains("endpointId") && j["endpointId"] == "{0.0.1.00000000}.{abc}");
	CHECK(j.contains("deviceName") && j["deviceName"] == "Microphone (USB Audio)");
}

void atomic_write()
{
	const fs::path dir = freshDir();
	const fs::path file = dir / L"CertiFried Studio App" / L"wake.json"; // the folder does not exist yet
	CHECK(!fs::exists(file.parent_path()));

	const json first = cf::makeWakeJson("computer", "default", "Mic/Aux");
	CHECK(cf::writeWakeJsonAtomic(file, first));
	CHECK(fs::exists(file));
	CHECK(json::parse(readAll(file), nullptr, false) == first);

	const json second = cf::makeWakeJson("jarvis", "{0.0.1.00000000}.{abc}", "Base Mic");
	CHECK(cf::writeWakeJsonAtomic(file, second));
	CHECK(json::parse(readAll(file), nullptr, false) == second);

	// Only wake.json is left in the folder (no temporary file).
	int entries = 0;
	for (const auto &e : fs::directory_iterator(file.parent_path())) {
		(void)e;
		++entries;
	}
	CHECK(entries == 1);

	// A file where the folder should be: false, no throw.
	const fs::path blocked = dir / L"blocker";
	writeAll(blocked, "x");
	CHECK(!cf::writeWakeJsonAtomic(blocked / L"wake.json", first));

	fs::remove_all(dir);
}

void run_command_quoted()
{
	const fs::path app = L"C:\\Program Files\\CertiFried Studio App";
	const std::wstring cmd = cf::wakeRunCommand(app);
	CHECK(cmd == L"\"C:\\Program Files\\CertiFried Studio App\\bin\\64bit\\wake\\certifried-wake.exe\"");
	CHECK(cmd.find(L' ') != std::wstring::npos);
	CHECK(cmd.front() == L'"' && cmd.back() == L'"');
	// Forward slashes become Windows' own.
	CHECK(cf::wakeRunCommand(fs::path(L"C:/Users/a b/AppData/Local/Programs/CertiFried Studio App")) ==
	      L"\"C:\\Users\\a b\\AppData\\Local\\Programs\\CertiFried Studio App\\bin\\64bit\\wake\\certifried-wake.exe\"");
	CHECK(cf::wakeExePath(app) ==
	      fs::path(L"C:\\Program Files\\CertiFried Studio App\\bin\\64bit\\wake\\certifried-wake.exe"));
}

void names()
{
	CHECK(std::wstring(cf::kWakeRunValue) == L"CertiFried Studio wake");
	CHECK(std::wstring(cf::kWakeWindowClass) == L"CertiFriedWake");
	CHECK(std::wstring(cf::kWakeMutex) == L"Local\\CertiFriedStudio-Wake");
	// The listener's own folder (ruling R17): its DLLs never sit next to certifried-studio.exe.
	CHECK(std::wstring(cf_wake_names::kListenerInApp) == L"bin\\64bit\\wake\\certifried-wake.exe");
	CHECK(std::wstring(cf_wake_names::kStudioFromListener) == L"..\\certifried-studio.exe");
	CHECK(std::wstring(cf_wake_names::kUpdateMutex) == L"Local\\CertiFriedStudioApp-UpdateInstalling");
	CHECK(std::string(cf::kWakeMenuText) == "Open the Studio by voice when it's closed");
}

} // namespace

int main()
{
	endpoint_from_wasapi();
	lead_word();
	voice_input();
	engine_settings_file();
	wake_json_shape();
	atomic_write();
	run_command_quoted();
	names();
	return CHECK_RESULT();
}
