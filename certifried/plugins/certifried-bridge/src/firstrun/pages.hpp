#pragma once

// The first-run wizard's pages (Task 4.1, wizard.hpp). Internal to src/firstrun. Qt UI thread only.

#include "firstrun/firstrun-rules.hpp"
#include "firstrun/wizard.hpp"

#include <QWizardPage>

#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QButtonGroup;
class QCheckBox;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;
class QTimer;

namespace cf::firstrun {

// Where OBS Studio's things are, as found when the wizard opened.
struct ObsSource {
	std::filesystem::path settingsDir; // %APPDATA%\obs-studio
	bool settingsFound = false;
	std::filesystem::path programDir; // its program folder (obs-plugins\64bit, data\obs-plugins), maybe not there
};

struct PluginOffer {
	std::vector<PluginChoice> choices;
	std::filesystem::path target; // C:\ProgramData\obs-studio\plugins, or <app>\plugins when portable
	bool portable = false;
	bool writable = false;
	PluginCopyMode mode = PluginCopyMode::Nothing;
	// CI only (CF_SMOKE_WIZARD=accept-all and CF_SMOKE_PLUGIN_UNELEVATED=denied): the unelevated attempt reports access
	// denied, so the accept-all run clicks the elevated copy (GitHub's runners elevate without a prompt).
	bool smokeElevate = false;
	std::vector<std::wstring> offered() const;
};

// What the pages found and what the person chose. Owned by the wizard.
struct WizardState {
	Context ctx;
	WizardMode mode = WizardMode::Full; // AfterSetupCopy: no OBS settings copy (Setup did it)
	bool fromMenu = false;              // Tools > CertiFried Studio > "Run the first-run wizard again"
	bool acceptAll = false; // CF_SMOKE_WIZARD=accept-all
	ObsSource obs;
	PluginOffer plugins;
	// page 1
	bool copySettings = false;
	std::vector<std::wstring> pluginsChosen; // Copy mode: copied at Finish
	std::vector<std::string> pluginLines;    // Elevate mode: what the elevated helper did, for the summary
	std::size_t pluginsCopied = 0;           // by the helper or at Finish: they load at the next start
	// page 2
	std::vector<std::string> studioLines;
	bool studioDone = false;
	// page 3
	std::optional<TierRecommendation> recommendation;
	bool applyTier = false;
	// Task 4.4a: the profile Apply changes keeps its canvas (profileKeepsCanvas, tierVideo); its canvas as page 1 found
	// it; "Also shrink the canvas" ticked (only offered when it is larger).
	bool keepCanvas = true;
	std::optional<VideoSize> profileCanvas;
	bool shrinkCanvas = false;
	// page 4: shown only when the copied profile records to plain MP4
	bool offerHybrid = false;
	bool hybridMp4 = false;
};

ObsSource findObsSource(bool acceptAll);
PluginOffer findPlugins(const ObsSource &obs, const Context &ctx, bool acceptAll);
// The profile of OBS Studio's settings that the copy would make current (its basic.ini text), or nullopt.
std::optional<std::string> stockCurrentProfileIni(const ObsSource &obs);
// The app's own current profile (its config root's user.ini, else global.ini), as on disk now.
std::optional<std::string> ownCurrentProfileIni(const std::filesystem::path &configRoot);

enum PageId { kPageObs = 0, kPageStudio, kPageTier, kPageRecording };

// OBS_FRONTEND_EVENT_EXIT (final review m4): an elevated plugin copy still running on its worker posts nothing to Qt
// after this (the app is closing; the helper itself ends by its own 5-minute deadline).
void closeElevatedCopies();

class ObsPage : public QWizardPage {
public:
	ObsPage(std::shared_ptr<WizardState> state, QWidget *parent = nullptr);
	bool validatePage() override;
	int nextId() const override;
	// "Copy plugins (Windows will ask for permission)": the person's click (or CI's smokeElevate run). Final review m4:
	// Windows' prompt and the helper (up to 5 minutes) run on a worker, so the app's window stays responsive; the page
	// says it is copying, and Next waits until it is done. A second call meanwhile does nothing.
	void copyElevated();
	bool copying() const { return copying_; }

private:
	std::vector<std::wstring> checkedPlugins() const;
	// UI thread: the worker's outcome.
	void elevatedDone(ElevatedCopy outcome, const std::vector<std::wstring> &copied,
			  const std::vector<std::wstring> &names);
	bool copying_ = false;

	std::shared_ptr<WizardState> state_;
	QCheckBox *copy_ = nullptr;
	QListWidget *plugins_ = nullptr;
	QPushButton *elevate_ = nullptr;
	QLabel *elevateResult_ = nullptr;
	QPlainTextEdit *steps_ = nullptr;
};

class StudioPage : public QWizardPage {
public:
	StudioPage(std::shared_ptr<WizardState> state, QWidget *parent = nullptr);
	~StudioPage() override;
	void initializePage() override;
	int nextId() const override;

private:
	void ask();
	void answered(bool ok, const nlohmann::json &value);
	void show(const std::vector<std::string> &lines);

	std::shared_ptr<WizardState> state_;
	QLabel *text_ = nullptr;
	QTimer *retry_ = nullptr;    // the engine was not running: ask again in a second
	QTimer *deadline_ = nullptr; // no answer by then: say so and go on
	std::shared_ptr<std::atomic<bool>> alive_;
	bool asked_ = false;
};

class TierPage : public QWizardPage {
public:
	TierPage(std::shared_ptr<WizardState> state, QWidget *parent = nullptr);
	void initializePage() override;
	bool validatePage() override;
	int nextId() const override;

private:
	void refresh(); // the text for the current choices, and the checkbox only with Apply

	std::shared_ptr<WizardState> state_;
	QLabel *text_ = nullptr;
	QRadioButton *apply_ = nullptr;
	QRadioButton *skip_ = nullptr;
	QCheckBox *shrink_ = nullptr; // "Also shrink the canvas to WxH. Your scenes will be rescaled." (default off)
	bool offerShrink_ = false;
};

class RecordingPage : public QWizardPage {
public:
	RecordingPage(std::shared_ptr<WizardState> state, QWidget *parent = nullptr);
	void initializePage() override;
	bool validatePage() override;
	int nextId() const override;

private:
	std::shared_ptr<WizardState> state_;
	QRadioButton *hybrid_ = nullptr;
	QRadioButton *keep_ = nullptr;
};

// The guard's recommendation, or nullopt (guard not loaded, PC not probed yet, or an answer that does not parse).
std::optional<TierRecommendation> guardRecommendation(std::string *why);
// The settings Apply writes, in plain words: `video` (tierVideo) for the canvas and output, `current` the profile's
// canvas now.
std::string recommendationText(const TierRecommendation &r, const TierVideo &video,
			       const std::optional<VideoSize> &current);

} // namespace cf::firstrun
