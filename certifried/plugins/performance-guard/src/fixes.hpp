#pragma once

// The guard's fixes (Task 3.3): each Fix is {id, liveSafe, apply(), revert()} (rules in core/fix-rules.hpp), applied
// by the person from the Performance dock or by auto mode, and always revertible to the values it saved.
//
//   lower_bitrate_10     live-safe. obs_encoder_update on the streaming output's video encoder, only when it reports
//                        OBS_ENCODER_CAP_DYN_BITRATE. In memory only: OBS sets the bitrate from the profile again at
//                        every stream start, so it ends with the stream.
//   hide_optional_sources live-safe. Hides visible scene items whose source has private setting cf_optional=true.
//   browser_fps_cap      live-safe for the person's own Apply. Browser sources to a custom 30 fps and "shut down when
//                        not visible". Never applied by auto mode (final review I1, spec 8: isAutoAllowed).
//   switch_encoder       not while live. The profile's stream encoder x264 -> the recommended H.264 hardware encoder
//                        (ruling R34), then the outputs are rebuilt (frontend proc certifried_reset_outputs, rule G01).
//   lower_output_res     not while live. Profile Video/OutputCX,CY one step down, then video and outputs reset.
//   lower_fps            not while live. Profile Video FPS one step down, then video and outputs reset.
//
// Revert paths that survive an exit or a crash:
//   - the profile fixes write their saved originals next to the change, in the same profile file and the same save
//     (section [CertiFriedGuard]); Undo works after a restart, and is dropped (nothing written back) when the person
//     changed the setting since;
//   - hide_optional_sources and browser_fps_cap keep their originals in memory and also write them into the scene
//     collection's module data (obs_frontend_add_save_callback), in the same file save as the hidden items and the
//     capped settings. OBS saves the collection at exit before any plugin hears of the exit, so they cannot be
//     reverted in time for that save; instead the next load of that collection reverts them (items still hidden are
//     shown, browser sources still at the capped values get their originals back). Switching to another collection
//     reverts them first (OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING comes before that save).
//
// Qt UI thread only, except liveNow() and outputsBusyNow().

#include "fix-rules.hpp"
#include "monitor.hpp"
#include "optional-sources.hpp"

#include <obs-frontend-api.h>
#include <obs.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace cf::guard {

// streaming || recording (thread-safe: the frontend keeps these as atomics).
bool liveNow();
// The rule in certifried/shared/output-busy.hpp without the frontend's proc: the frontend runs an output (atomics), any
// libobs output is active or reconnecting, or a watched output signalled "starting" and has not started or stopped.
// Thread-safe (the smoke vendor asks from obs-websocket's thread).
bool outputsBusyNow();
// The full rule the not-live fixes need false right before a video reset: refreshes the output watch, then
// outputsBusyNow() or the frontend's own word (proc certifried_frontend_busy, rule G01: an output runs or a stream is
// being prepared). The frontend's certifried_reset_outputs applies the same rule itself. Qt UI thread only.
bool outputsBusyForReset();
// Every frontend event goes through this (UI thread): new outputs are watched at the *_STARTING events.
void noteOutputEvent(enum obs_frontend_event event);
// UI thread, once a second: watch outputs created since (plugins' outputs too).
void refreshOutputWatch();

// What the dock shows for one fix.
struct FixView {
	FixId fix = FixId::LowerBitrate10;
	bool suggested = false; // a current finding points at it
	bool applied = false;
	bool byAuto = false;
	bool available = false;  // there is something to change now
	bool allowedNow = false; // canApply(fix, outputsBusyForReset())
	std::string detail;      // what it would change, or why it cannot
};

// The smoke test's word for a fix's button: hidden, apply, waiting (not while live), unavailable, undo.
const char *buttonState(const FixView &v);

class FixManager {
public:
	// Collection journal hook; call at obs_module_load (removed by detach()).
	void addSaveCallback();
	// FINISHED_LOADING: reads the profile's journal.
	void attach();
	// EXIT.
	void detach();

	void onSnapshot(const MonitorSnapshot &snap);
	void onFrontendEvent(enum obs_frontend_event event);

	// The person's buttons. message gets one plain sentence about the result.
	bool apply(FixId fix, std::string &message);
	bool revert(FixId fix, std::string &message);

	std::vector<FixView> views() const;
	bool canApplyNow(FixId fix) const { return canApply(fix, outputsBusyForReset()); }

	void setAuto(bool on);
	bool autoOn() const { return auto_.enabled(); }

	std::function<void()> changed; // the dock refreshes

private:
	struct BitrateApplied {
		OBSWeakEncoder encoder;
		int64_t original = 0, applied = 0;
	};
	struct BrowserApplied {
		std::string uuid;
		BrowserFps original, applied;
	};
	struct ConfigChange {
		std::string section, key, value;
	};

	static void saveCallback(obs_data_t *data, bool saving, void *priv);
	void saveJournal(obs_data_t *data) const;
	void revertJournal(obs_data_t *data);

	bool isApplied(FixId fix) const;
	bool available(FixId fix, std::string *detail) const;
	bool applyInternal(FixId fix, std::string &message);
	bool revertInternal(FixId fix, std::string &message);

	// lower_bitrate_10
	bool bitrateAvailable(std::string *detail, int64_t *current = nullptr) const;
	bool applyBitrate(std::string &message);
	bool revertBitrate(std::string &message);
	// hide_optional_sources
	bool applyHide(std::string &message);
	bool revertHide(std::string &message);
	// browser_fps_cap
	std::vector<BrowserApplied> browserPlan() const;
	bool applyBrowser(std::string &message);
	bool revertBrowser(std::string &message);
	// switch_encoder, lower_output_res, lower_fps
	std::optional<std::vector<ConfigChange>> profilePlan(FixId fix, std::string *detail) const;
	bool profileApplied(FixId fix) const;
	bool applyProfile(FixId fix, std::string &message);
	bool revertProfile(FixId fix, std::string &message);
	void dropStaleProfileJournals();

	void runAuto(double now);
	void notify();

	std::vector<Finding> findings_;
	std::optional<PcFacts> facts_;
	std::optional<Recommendation> recommendation_;
	std::optional<BitrateApplied> bitrate_;
	std::vector<ItemRef> hidden_;
	std::vector<BrowserApplied> browsers_;
	AutoMode auto_;
	bool attached_ = false;
	bool saveCallback_ = false;
};

} // namespace cf::guard
