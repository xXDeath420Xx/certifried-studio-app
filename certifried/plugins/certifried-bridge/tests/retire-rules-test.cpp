// updater/retire-rules.hpp (Task 4.3): when the app offers to remove the older Electron CertiFried Studio, and what
// it accepts from Electron Studio's uninstall entry.
#include "check.hpp"
#include "updater/retire-rules.hpp"

#include <string>

using cf::RetireAnswer;
using cf::RetireOffer;

static cf::ReleaseInfo release(const char *version, bool prerelease)
{
	return cf::ReleaseInfo{*cf::parseVersion(version), prerelease, std::nullopt};
}

int main()
{
	// ---- the gate (controller ruling: beta / stable+already-answered / stable+not-installed / stable+installed)

	// A beta (or a version not known to be stable) never shows it, whatever else holds.
	CHECK(cf::retireOffer(false, RetireAnswer::None, true) == RetireOffer::HiddenBeta);
	CHECK(cf::retireOffer(false, RetireAnswer::None, false) == RetireOffer::HiddenBeta);
	CHECK(cf::retireOffer(false, RetireAnswer::Kept, true) == RetireOffer::HiddenBeta);
	CHECK(cf::retireOffer(false, RetireAnswer::Removed, true) == RetireOffer::HiddenBeta);
	// Stable, already answered: never again (Keep or Remove).
	CHECK(cf::retireOffer(true, RetireAnswer::Kept, true) == RetireOffer::HiddenAnswered);
	CHECK(cf::retireOffer(true, RetireAnswer::Removed, true) == RetireOffer::HiddenAnswered);
	CHECK(cf::retireOffer(true, RetireAnswer::Kept, false) == RetireOffer::HiddenAnswered);
	// Stable, not installed.
	CHECK(cf::retireOffer(true, RetireAnswer::None, false) == RetireOffer::HiddenNotInstalled);
	// Stable, installed, not asked yet: shown.
	CHECK(cf::retireOffer(true, RetireAnswer::None, true) == RetireOffer::Show);

	// ---- the answer as kept in updater.json
	CHECK(std::string(cf::retireAnswerName(RetireAnswer::None)).empty());
	CHECK(std::string(cf::retireAnswerName(RetireAnswer::Kept)) == "kept");
	CHECK(std::string(cf::retireAnswerName(RetireAnswer::Removed)) == "removed");
	CHECK(cf::parseRetireAnswer("kept") == RetireAnswer::Kept);
	CHECK(cf::parseRetireAnswer("removed") == RetireAnswer::Removed);
	CHECK(cf::parseRetireAnswer("") == RetireAnswer::None);
	CHECK(cf::parseRetireAnswer("Kept") == RetireAnswer::None);
	CHECK(cf::parseRetireAnswer("yes") == RetireAnswer::None);

	// ---- is the running version a stable release?
	const auto running = *cf::parseVersion("33.0.3-cf.120");
	CHECK(cf::releasedAsStable({release("33.0.3-cf.120", false)}, running) == std::optional<bool>(true));
	CHECK(cf::releasedAsStable({release("33.0.3-cf.120", true)}, running) == std::optional<bool>(false));
	// Not listed (another version only, or nothing): unknown.
	CHECK(!cf::releasedAsStable({release("33.0.3-cf.121", false), release("33.0.3-cf.119", false)}, running));
	CHECK(!cf::releasedAsStable({}, running));
	// A newer stable release does not make this beta stable.
	CHECK(cf::releasedAsStable({release("33.0.3-cf.121", false), release("33.0.3-cf.120", true)}, running) ==
	      std::optional<bool>(false));

	// ---- Electron Studio's UninstallString
	const std::string good = "C:\\Users\\crawf\\AppData\\Local\\Programs\\CertiFried Studio\\Uninstall CertiFried "
				 "Studio.exe";
	CHECK(cf::electronUninstallerPath("\"" + good + "\" /currentuser") == good);
	CHECK(cf::electronUninstallerPath("\"" + good + "\"") == good);
	CHECK(cf::electronUninstallerPath("  \"" + good + "\" /currentuser /S") == good);
	// Another folder the person chose at install time is fine; the name decides.
	CHECK(cf::electronUninstallerPath("\"D:\\Apps\\CFS\\uninstall certifried studio.EXE\" /currentuser") ==
	      "D:\\Apps\\CFS\\uninstall certifried studio.EXE");
	// Non-ASCII user names (UTF-8) are fine.
	CHECK(cf::electronUninstallerPath("\"C:\\Users\\J\xC3\xBCrgen\\AppData\\Local\\Programs\\CertiFried "
					  "Studio\\Uninstall CertiFried Studio.exe\" /currentuser") ==
	      "C:\\Users\\J\xC3\xBCrgen\\AppData\\Local\\Programs\\CertiFried Studio\\Uninstall CertiFried Studio.exe");
	// Not quoted, empty, unterminated.
	CHECK(cf::electronUninstallerPath(good + " /currentuser").empty());
	CHECK(cf::electronUninstallerPath("").empty());
	CHECK(cf::electronUninstallerPath("\"\"").empty());
	CHECK(cf::electronUninstallerPath("\"" + good).empty());
	// Some other program.
	CHECK(cf::electronUninstallerPath("\"C:\\Windows\\System32\\cmd.exe\" /c del").empty());
	CHECK(cf::electronUninstallerPath("\"C:\\x\\Uninstall CertiFried Studio.exe.bat\"").empty());
	CHECK(cf::electronUninstallerPath("\"C:\\x\\NotUninstall CertiFried Studio.exe\"").empty());
	// Not an absolute local path.
	CHECK(cf::electronUninstallerPath("\"Uninstall CertiFried Studio.exe\"").empty());
	CHECK(cf::electronUninstallerPath("\"x\\Uninstall CertiFried Studio.exe\"").empty());
	CHECK(cf::electronUninstallerPath("\"C:Uninstall CertiFried Studio.exe\"").empty());
	CHECK(cf::electronUninstallerPath("\"\\\\server\\share\\Uninstall CertiFried Studio.exe\"").empty());
	CHECK(cf::electronUninstallerPath("\"\\\\?\\C:\\x\\Uninstall CertiFried Studio.exe\"").empty());
	CHECK(cf::electronUninstallerPath("\"1:\\x\\Uninstall CertiFried Studio.exe\"").empty());
	// Tricks inside the path.
	CHECK(cf::electronUninstallerPath("\"C:\\x\\..\\Uninstall CertiFried Studio.exe\"").empty());
	CHECK(cf::electronUninstallerPath("\"C:\\x\\.\\Uninstall CertiFried Studio.exe\"").empty());
	CHECK(cf::electronUninstallerPath("\"C:\\x\\a.\\Uninstall CertiFried Studio.exe\"").empty());
	CHECK(cf::electronUninstallerPath("\"C:\\x \\Uninstall CertiFried Studio.exe\"").empty());
	CHECK(cf::electronUninstallerPath("\"C:\\x\\\\Uninstall CertiFried Studio.exe\"").empty());
	CHECK(cf::electronUninstallerPath("\"C:\\x:ads\\Uninstall CertiFried Studio.exe\"").empty());
	CHECK(cf::electronUninstallerPath("\"C:\\x\\Uninstall CertiFried Studio.exe:ads\"").empty());
	CHECK(cf::electronUninstallerPath("\"C:/x/Uninstall CertiFried Studio.exe\"").empty());
	CHECK(cf::electronUninstallerPath(std::string("\"C:\\x\\\nUninstall CertiFried Studio.exe\"")).empty());
	CHECK(cf::electronUninstallerPath(std::string("\"C:\\x\\Uninstall CertiFried Studio.exe ") + "\"").empty());
	// Too long.
	CHECK(cf::electronUninstallerPath("\"C:\\" + std::string(1100, 'a') + "\\Uninstall CertiFried Studio.exe\"")
		      .empty());
	CHECK(!cf::electronUninstallerPath("\"C:\\" + std::string(900, 'a') + "\\Uninstall CertiFried Studio.exe\"")
		       .empty());

	// ---- the entry's DisplayName
	CHECK(cf::isElectronStudioDisplayName("CertiFried Studio 0.2.33"));
	CHECK(cf::isElectronStudioDisplayName("CertiFried Studio 1.0.0"));
	CHECK(!cf::isElectronStudioDisplayName("CertiFried Studio (new) 33.0.3-cf.102"));
	CHECK(!cf::isElectronStudioDisplayName("CertiFried Studio App 33.0.3-cf.152")); // this app's name since cf.152
	CHECK(!cf::isElectronStudioDisplayName("CertiFried Studio"));
	CHECK(!cf::isElectronStudioDisplayName("CertiFried Studio "));
	CHECK(!cf::isElectronStudioDisplayName("OBS Studio 31.0.0"));
	CHECK(!cf::isElectronStudioDisplayName(""));

	// ---- the arguments: per-user and silent, nothing else
	const auto args = cf::electronUninstallArguments();
	CHECK(args.size() == 2 && args[0] == "/currentuser" && args[1] == "/S");

	return CHECK_RESULT();
}
