#include "check.hpp"
#include "tray/tray-rules.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

using json = nlohmann::json;

namespace {

json item(const std::string &id, const std::string &label, json enabled = true)
{
	json j{{"id", id}, {"label", label}};
	if (!enabled.is_null()) {
		j["enabled"] = enabled;
	}
	return j;
}

bool refused(const json &params)
{
	std::vector<cf::TrayItem> out{{"keep", "Keep", true}};
	const std::string why = cf::parseTraySet(params, out);
	return !why.empty() && out.size() == 1 && out[0].id == "keep";
}

} // namespace

int main()
{
	// Studio's tray menu as main.js builds it (electron-shim.js: ids t<index>, separators left out).
	const json studioMenu{{"items", json::array({
						item("t0", "Open CertiFried Studio"),
						item("t1", "CertiFried: Connected · OBS: Connected", false),
						item("t3", "Stop all sounds"),
						item("t4", "Reconnect"),
						item("t6", "Updates: up to date", false),
						item("t7", "Check for updates"),
						item("t9", "Quit"),
					})}};
	std::vector<cf::TrayItem> items;
	CHECK(cf::parseTraySet(studioMenu, items).empty());
	CHECK(items.size() == 6); // Quit left out (ruling R9)
	CHECK(items[0].id == "t0" && items[0].label == "Open CertiFried Studio" && items[0].enabled);
	CHECK(items[1].id == "t1" && !items[1].enabled);
	CHECK(items[1].label == "CertiFried: Connected · OBS: Connected"); // UTF-8 kept
	for (const auto &it : items) {
		CHECK(it.label != "Quit");
	}

	// enabled may be left out (true) or null (true)
	CHECK(cf::parseTraySet(json{{"items", json::array({item("a", "A", nullptr)})}}, items).empty());
	CHECK(items.size() == 1 && items[0].enabled);
	CHECK(cf::parseTraySet(json{{"items", json::array()}}, items).empty());
	CHECK(items.empty());
	// Only the label "Quit" is Studio's quit item
	CHECK(cf::isStudioQuitItem({"t9", "Quit", true}));
	CHECK(cf::isStudioQuitItem({"t9", " Quit ", true}));
	CHECK(!cf::isStudioQuitItem({"t9", "Quit Voicemeeter", true}));
	CHECK(!cf::isStudioQuitItem({"t9", "Stop all sounds", true}));

	CHECK(refused(json()));
	CHECK(refused(json{{"items", nullptr}}));
	CHECK(refused(json{{"items", json::object()}}));
	CHECK(refused(json{{"items", json::array({"x"})}}));
	CHECK(refused(json{{"items", json::array({item("", "A")})}}));
	CHECK(refused(json{{"items", json::array({item("a b", "A")})}}));
	CHECK(refused(json{{"items", json::array({item(std::string(65, 'a'), "A")})}}));
	CHECK(refused(json{{"items", json::array({item("a", "")})}}));
	CHECK(refused(json{{"items", json::array({item("a", std::string(201, 'x'))})}}));
	CHECK(refused(json{{"items", json::array({item("a", "A\tB")})}}));
	CHECK(refused(json{{"items", json::array({item("a", "A", "yes")})}}));
	CHECK(refused(json{{"items", json::array({json{{"id", 1}, {"label", "A"}}})}}));
	CHECK(refused(json{{"items", json::array({item("a", "A"), item("a", "B")})}}));
	{
		json many = json::array();
		for (int i = 0; i < 33; i++) {
			many.push_back(item("t" + std::to_string(i), "X"));
		}
		CHECK(refused(json{{"items", many}}));
	}

	return CHECK_RESULT();
}
