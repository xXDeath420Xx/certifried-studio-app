// updater/quit-words.hpp (wake-to-open final review, Important 2): with close to tray on, the updater's texts say to
// quit the app (closing the window only hides it), otherwise to close it.

#include "updater/quit-words.hpp"

#include "check.hpp"

#include <string>

namespace {

void close_hides_only_with_both_settings()
{
	CHECK(cf::closeHidesToTray(true, true));
	CHECK(!cf::closeHidesToTray(true, false)); // no tray icon: rule T05 closes as before
	CHECK(!cf::closeHidesToTray(false, true));
	CHECK(!cf::closeHidesToTray(false, false));
}

void words()
{
	CHECK(cf::whenItQuits(false, "the app") == "when you close the app");
	CHECK(cf::whenItQuits(true, "the app") ==
	      "when you quit the app (File > Exit, or Exit in the tray icon's menu)");
	CHECK(cf::whenItQuits(false, "CertiFried Studio") == "when you close CertiFried Studio");
	CHECK(cf::whenItQuits(true, "CertiFried Studio") ==
	      "when you quit CertiFried Studio (File > Exit, or Exit in the tray icon's menu)");
}

} // namespace

int main()
{
	close_hides_only_with_both_settings();
	words();
	return CHECK_RESULT();
}
