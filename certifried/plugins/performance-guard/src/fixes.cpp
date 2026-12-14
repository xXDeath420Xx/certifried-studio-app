#include "fixes.hpp"

// obs.h and obs-frontend-api.h (through fixes.hpp) come first: the shared rule watches libobs outputs and knows the
// frontend's start events.
#define CF_OUTPUT_BUSY_LIBOBS
#define CF_OUTPUT_BUSY_FRONTEND
#include "output-busy.hpp"

#include <obs-module.h>
#include <util/config-file.h>
#include <util/dstr.h>

#include <QCoreApplication>
#include <QMetaObject>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace cf::guard {

namespace {

constexpr const char *kModuleKey = "certifried-performance-guard"; // the collection's module data
constexpr const char *kJournal = "CertiFriedGuard";                // the profile's section
constexpr size_t kMaxBrowsers = 256;
constexpr size_t kMaxJournalValue = 256;
constexpr int kMaxJournalChanges = 4;

bool safeUuid(const std::string &s)
{
	if (s.empty() || s.size() > 64) {
		return false;
	}
	return std::all_of(s.begin(), s.end(), [](char c) {
		return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == '-';
	});
}

// The rebuild OBS's Settings dialog does after an output change (frontend proc from rule G01). False when it is not
// there or an output is running.
bool resetOutputs()
{
	proc_handler_t *ph = obs_get_proc_handler();
	if (!ph) {
		return false;
	}
	calldata_t cd;
	calldata_init(&cd);
	const bool ok = proc_handler_call(ph, "certifried_reset_outputs", &cd) && calldata_bool(&cd, "done");
	calldata_free(&cd);
	return ok;
}

std::string fpsText(uint32_t num, uint32_t den)
{
	if (den == 0) {
		return "?";
	}
	char buf[32];
	if (num % den == 0) {
		std::snprintf(buf, sizeof buf, "%u", num / den);
	} else {
		std::snprintf(buf, sizeof buf, "%.2f", static_cast<double>(num) / den);
	}
	return buf;
}

std::string resText(uint32_t w, uint32_t h)
{
	return std::to_string(w) + "x" + std::to_string(h);
}

// The (section, key) pairs a fix may change: the only ones a journal read back from the profile file can restore.
bool journalKeyAllowed(FixId fix, const std::string &section, const std::string &key)
{
	switch (fix) {
	case FixId::SwitchEncoder:
		return (section == "SimpleOutput" && key == "StreamEncoder") ||
		       (section == "AdvOut" && key == "Encoder");
	case FixId::LowerOutputRes:
		return section == "Video" && (key == "OutputCX" || key == "OutputCY");
	case FixId::LowerFps:
		return section == "Video" && (key == "FPSType" || key == "FPSNum" || key == "FPSDen");
	default:
		return false;
	}
}

struct JournalEntry {
	std::string section, key, original, applied;
	bool had = false;
};

std::string jkey(FixId fix, int i, const char *field)
{
	return std::string(fixId(fix)) + "." + std::to_string(i) + "." + field;
}

std::string jcount(FixId fix)
{
	return std::string(fixId(fix)) + ".count";
}

std::string cfgString(config_t *cfg, const char *section, const char *key)
{
	const char *v = config_get_string(cfg, section, key);
	return v ? std::string(v, strnlen(v, kMaxJournalValue + 1)) : std::string();
}

// nullopt: no journal. An empty vector: a journal that is not valid (to be dropped).
std::optional<std::vector<JournalEntry>> readJournal(config_t *cfg, FixId fix)
{
	if (!cfg || !config_has_user_value(cfg, kJournal, jcount(fix).c_str())) {
		return std::nullopt;
	}
	const int64_t n = config_get_int(cfg, kJournal, jcount(fix).c_str());
	std::vector<JournalEntry> out;
	if (n < 1 || n > kMaxJournalChanges) {
		return out;
	}
	for (int i = 0; i < n; ++i) {
		JournalEntry e;
		e.section = cfgString(cfg, kJournal, jkey(fix, i, "s").c_str());
		e.key = cfgString(cfg, kJournal, jkey(fix, i, "k").c_str());
		e.original = cfgString(cfg, kJournal, jkey(fix, i, "orig").c_str());
		e.applied = cfgString(cfg, kJournal, jkey(fix, i, "new").c_str());
		e.had = config_get_bool(cfg, kJournal, jkey(fix, i, "had").c_str());
		if (!journalKeyAllowed(fix, e.section, e.key) || e.original.size() > kMaxJournalValue ||
		    e.applied.size() > kMaxJournalValue || e.applied.empty()) {
			return std::vector<JournalEntry>{};
		}
		out.push_back(std::move(e));
	}
	return out;
}

void eraseJournal(config_t *cfg, FixId fix)
{
	config_remove_value(cfg, kJournal, jcount(fix).c_str());
	for (int i = 0; i < kMaxJournalChanges; ++i) {
		for (const char *field : {"s", "k", "orig", "new", "had"}) {
			config_remove_value(cfg, kJournal, jkey(fix, i, field).c_str());
		}
	}
}

bool journalStillApplied(config_t *cfg, const std::vector<JournalEntry> &j)
{
	if (j.empty()) {
		return false;
	}
	for (const JournalEntry &e : j) {
		if (cfgString(cfg, e.section.c_str(), e.key.c_str()) != e.applied) {
			return false;
		}
	}
	return true;
}

std::vector<OBSSource> browserSources()
{
	std::vector<OBSSource> out;
	obs_enum_sources(
		[](void *param, obs_source_t *source) {
			auto *v = static_cast<std::vector<OBSSource> *>(param);
			const char *id = obs_source_get_unversioned_id(source);
			if (id && std::strcmp(id, "browser_source") == 0 && v->size() < kMaxBrowsers) {
				v->emplace_back(source);
			}
			return true;
		},
		&out);
	return out;
}

BrowserFps readBrowser(obs_source_t *source)
{
	OBSDataAutoRelease s = obs_source_get_settings(source);
	BrowserFps b;
	if (s) {
		b.fpsCustom = obs_data_get_bool(s, "fps_custom");
		b.fps = obs_data_get_int(s, "fps");
		b.shutdown = obs_data_get_bool(s, "shutdown");
	}
	return b;
}

void writeBrowser(obs_source_t *source, const BrowserFps &b)
{
	OBSDataAutoRelease d = obs_data_create();
	obs_data_set_bool(d, "fps_custom", b.fpsCustom);
	obs_data_set_int(d, "fps", b.fps);
	obs_data_set_bool(d, "shutdown", b.shutdown);
	obs_source_update(source, d);
}

double obsFps()
{
	obs_video_info ovi{};
	if (!obs_get_video_info(&ovi) || ovi.fps_den == 0) {
		return std::nan("");
	}
	return static_cast<double>(ovi.fps_num) / ovi.fps_den;
}

bool contains(const std::vector<FixId> &v, FixId f)
{
	return std::find(v.begin(), v.end(), f) != v.end();
}

} // namespace

bool liveNow()
{
	return obs_frontend_streaming_active() || obs_frontend_recording_active();
}

namespace {
// Every libobs output's start signals (refresh() on the UI thread; callbacks from any thread). Static in a pinned module:
// libobs may call it until each output is destroyed.
cf::OutputWatch g_watch;
bool g_frontendProcMissingLogged = false;
// UI thread: OBS_FRONTEND_EVENT_FINISHED_LOADING was seen, so the frontend's procs exist (final review m2).
bool g_frontendLoaded = false;

// The frontend's own view (proc certifried_frontend_busy, rule G01): an output runs, or a stream is being prepared
// (setupStreamingGuard not ready). UI thread. Before FINISHED_LOADING (the proc is registered after the modules load)
// and without the proc (a frontend built without G01) the answer is "busy": a video reset is never risked without the
// frontend's word. Only a proc still missing after FINISHED_LOADING is logged (frontendBusyAnswer).
bool frontendBusyProc()
{
	if (!g_frontendLoaded) {
		return frontendBusyAnswer(false, false, false).busy;
	}
	proc_handler_t *ph = obs_get_proc_handler();
	calldata_t cd;
	calldata_init(&cd);
	const bool found = ph && proc_handler_call(ph, "certifried_frontend_busy", &cd);
	const FrontendBusy answer = frontendBusyAnswer(true, found, found && calldata_bool(&cd, "busy"));
	const bool busy = answer.busy;
	calldata_free(&cd);
	if (answer.warnMissing && !g_frontendProcMissingLogged) {
		g_frontendProcMissingLogged = true;
		blog(LOG_WARNING,
		     "[performance-guard] the frontend has no certifried_frontend_busy proc; the fixes that "
		     "need the outputs stopped stay unavailable");
	}
	return busy;
}
} // namespace

void noteOutputEvent(enum obs_frontend_event event)
{
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
		g_frontendLoaded = true;
	}
	// The frontend creates its outputs before *_STARTING and starts them right after: watch them now.
	if (cf::isOutputStartingEvent(event)) {
		g_watch.refresh();
	}
}

void refreshOutputWatch()
{
	g_watch.refresh();
}

bool outputsBusyNow()
{
	const bool frontend = liveNow() || obs_frontend_replay_buffer_active() || obs_frontend_virtualcam_active();
	return cf::outputsBusy(frontend, cf::OutputWatch::anyActive(), g_watch.anyStarting());
}

bool outputsBusyForReset()
{
	g_watch.refresh();
	return outputsBusyNow() || frontendBusyProc();
}

const char *buttonState(const FixView &v)
{
	if (!v.suggested && !v.applied) {
		return "hidden";
	}
	if (v.applied) {
		return v.allowedNow ? "undo" : "waiting";
	}
	if (!v.allowedNow) {
		return "waiting";
	}
	return v.available ? "apply" : "unavailable";
}

// ---- Lifecycle --------------------------------------------------------------------------------------------------------

void FixManager::addSaveCallback()
{
	if (!saveCallback_) {
		obs_frontend_add_save_callback(&FixManager::saveCallback, this);
		saveCallback_ = true;
	}
}

void FixManager::attach()
{
	attached_ = true;
	dropStaleProfileJournals();
	notify();
}

void FixManager::detach()
{
	attached_ = false;
	if (saveCallback_) {
		obs_frontend_remove_save_callback(&FixManager::saveCallback, this);
		saveCallback_ = false;
	}
	changed = nullptr;
	// The encoder's weak reference goes now, while libobs still runs (this object is static and outlives it). The
	// encoder's settings come from the profile at the next start anyway.
	bitrate_.reset();
}

void FixManager::onFrontendEvent(enum obs_frontend_event event)
{
	std::string ignored;
	switch (event) {
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		// Before OBS saves the collection it leaves: put its sources back first.
		if (!hidden_.empty()) {
			revertHide(ignored);
		}
		if (!browsers_.empty()) {
			revertBrowser(ignored);
		}
		auto_.forget(FixId::HideOptionalSources);
		auto_.forget(FixId::BrowserFpsCap);
		notify();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		// OBS sets the bitrate from the profile again at the next stream start. An encoder the stream shared with a
		// recording that still runs (Advanced output, "use stream encoder") keeps going, though: put it back then.
		if (bitrate_) {
			OBSEncoderAutoRelease enc = obs_weak_encoder_get_encoder(bitrate_->encoder);
			if (enc && obs_encoder_active(enc)) {
				revertBitrate(ignored);
				blog(LOG_INFO,
				     "[performance-guard] fix lower_bitrate_10 undone: the stream ended, its encoder runs on");
			} else {
				bitrate_.reset();
				blog(LOG_INFO, "[performance-guard] fix lower_bitrate_10 ended with the stream");
			}
		}
		auto_.forget(FixId::LowerBitrate10);
		notify();
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		dropStaleProfileJournals();
		notify();
		break;
	default:
		break;
	}
}

void FixManager::onSnapshot(const MonitorSnapshot &snap)
{
	if (snap.facts) {
		facts_ = snap.facts;
	}
	if (snap.recommendation) {
		recommendation_ = snap.recommendation;
	}
	findings_ = snap.findings;
	if (snap.seq > 0 && attached_) {
		runAuto(snap.monoSeconds);
	}
}

void FixManager::notify()
{
	if (changed) {
		changed();
	}
}

// ---- Auto mode --------------------------------------------------------------------------------------------------------

void FixManager::setAuto(bool on)
{
	if (on == auto_.enabled()) {
		return;
	}
	if (on) {
		auto_.enable();
		blog(LOG_INFO, "[performance-guard] auto-fix while live: on");
	} else {
		for (const AutoMode::Action &a : auto_.disable()) {
			std::string message;
			if (isApplied(a.fix)) {
				revertInternal(a.fix, message);
			}
		}
		blog(LOG_INFO, "[performance-guard] auto-fix while live: off (its fixes were undone)");
	}
	notify();
}

void FixManager::runAuto(double now)
{
	const auto actions = auto_.tick(now, liveNow(), findings_, [this](FixId f) {
		return canApplyNow(f) && !isApplied(f) && available(f, nullptr);
	});
	bool any = false;
	for (const AutoMode::Action &a : actions) {
		std::string message;
		if (a.kind == AutoMode::Action::Kind::Apply) {
			if (!applyInternal(a.fix, message)) {
				auto_.forget(a.fix, true);
			} else {
				blog(LOG_INFO, "[performance-guard] auto-fix applied %s", fixId(a.fix));
			}
		} else if (isApplied(a.fix)) {
			revertInternal(a.fix, message);
			blog(LOG_INFO, "[performance-guard] auto-fix undid %s after 5 minutes without problems",
			     fixId(a.fix));
		}
		any = true;
	}
	if (any) {
		notify();
	}
}

// ---- The person's buttons ---------------------------------------------------------------------------------------------

bool FixManager::apply(FixId fix, std::string &message)
{
	if (!canApplyNow(fix)) {
		message = kAvailableAfterStop;
		return false;
	}
	if (isApplied(fix)) {
		message = "It is already applied.";
		return false;
	}
	const bool ok = applyInternal(fix, message);
	blog(LOG_INFO, "[performance-guard] fix %s %s by the person", fixId(fix), ok ? "applied" : "not applied");
	notify();
	return ok;
}

bool FixManager::revert(FixId fix, std::string &message)
{
	if (!canApplyNow(fix)) {
		message = kAvailableAfterStop;
		return false;
	}
	auto_.forget(fix);
	const bool ok = revertInternal(fix, message);
	blog(LOG_INFO, "[performance-guard] fix %s undone by the person", fixId(fix));
	notify();
	return ok;
}

bool FixManager::applyInternal(FixId fix, std::string &message)
{
	try {
		switch (fix) {
		case FixId::LowerBitrate10:
			return applyBitrate(message);
		case FixId::HideOptionalSources:
			return applyHide(message);
		case FixId::BrowserFpsCap:
			return applyBrowser(message);
		case FixId::SwitchEncoder:
		case FixId::LowerOutputRes:
		case FixId::LowerFps:
			return applyProfile(fix, message);
		}
	} catch (...) {
		message = "The fix could not be applied.";
	}
	return false;
}

bool FixManager::revertInternal(FixId fix, std::string &message)
{
	try {
		switch (fix) {
		case FixId::LowerBitrate10:
			return revertBitrate(message);
		case FixId::HideOptionalSources:
			return revertHide(message);
		case FixId::BrowserFpsCap:
			return revertBrowser(message);
		case FixId::SwitchEncoder:
		case FixId::LowerOutputRes:
		case FixId::LowerFps:
			return revertProfile(fix, message);
		}
	} catch (...) {
		message = "The fix could not be undone.";
	}
	return false;
}

bool FixManager::isApplied(FixId fix) const
{
	switch (fix) {
	case FixId::LowerBitrate10:
		return bitrate_.has_value();
	case FixId::HideOptionalSources:
		return !hidden_.empty();
	case FixId::BrowserFpsCap:
		return !browsers_.empty();
	case FixId::SwitchEncoder:
	case FixId::LowerOutputRes:
	case FixId::LowerFps:
		return profileApplied(fix);
	}
	return false;
}

bool FixManager::available(FixId fix, std::string *detail) const
{
	try {
		switch (fix) {
		case FixId::LowerBitrate10:
			return bitrateAvailable(detail);
		case FixId::HideOptionalSources: {
			if (!visibleOptionalItems().empty()) {
				if (detail) {
					*detail = std::to_string(optionalSourceCount()) +
						  " source(s) are marked optional.";
				}
				return true;
			}
			if (detail) {
				*detail = optionalSourceCount() == 0
						  ? "No source is marked yet: right-click a source and choose \"" +
							    std::string(kOptionalMenuText) + "\"."
						  : "The optional sources are already hidden.";
			}
			return false;
		}
		case FixId::BrowserFpsCap: {
			const size_t n = browserPlan().size();
			if (detail) {
				*detail =
					n ? std::to_string(n) + " browser source(s) would change."
					  : "No browser source draws faster than 30 fps or keeps running while hidden.";
			}
			return n > 0;
		}
		case FixId::SwitchEncoder:
		case FixId::LowerOutputRes:
		case FixId::LowerFps:
			return profilePlan(fix, detail).has_value();
		}
	} catch (...) {
	}
	return false;
}

std::vector<FixView> FixManager::views() const
{
	std::vector<FixView> out;
	const std::vector<FixId> suggested = fixesFor(findings_);
	const bool busy = outputsBusyForReset();
	for (FixId fix : kAllFixes) {
		FixView v;
		v.fix = fix;
		v.suggested = contains(suggested, fix);
		v.applied = isApplied(fix);
		v.byAuto = contains(auto_.applied(), fix);
		v.allowedNow = canApply(fix, busy);
		if (v.applied) {
			v.available = true;
			v.detail = v.byAuto ? "Applied by auto-fix." : "Applied.";
			if (fix == FixId::LowerBitrate10 && bitrate_) {
				v.detail += " " + std::to_string(bitrate_->original) + " -> " +
					    std::to_string(bitrate_->applied) + " kbps.";
			}
			if (fix == FixId::HideOptionalSources) {
				v.detail += " " + std::to_string(hidden_.size()) + " item(s) hidden.";
			}
			if (fix == FixId::BrowserFpsCap) {
				v.detail += " " + std::to_string(browsers_.size()) + " browser source(s) capped.";
			}
		} else if (v.suggested) {
			v.available = available(fix, &v.detail);
		}
		out.push_back(std::move(v));
	}
	return out;
}

// ---- lower_bitrate_10 -------------------------------------------------------------------------------------------------

namespace {
// Final review m10: the recording output uses the stream's own video encoder (Simple mode, "Same as stream").
bool recordingSharesEncoder(obs_encoder_t *streamEncoder)
{
	if (!streamEncoder) {
		return false;
	}
	OBSOutputAutoRelease rec = obs_frontend_get_recording_output();
	return rec && obs_output_get_video_encoder(rec) == streamEncoder;
}
} // namespace

bool FixManager::bitrateAvailable(std::string *detail, int64_t *current) const
{
	auto why = [&](const char *text) {
		if (detail) {
			*detail = text;
		}
		return false;
	};
	if (!obs_frontend_streaming_active()) {
		return why("Only while streaming.");
	}
	if (config_t *cfg = obs_frontend_get_profile_config();
	    cfg && config_get_bool(cfg, "Output", "DynamicBitrate")) {
		return why("OBS's own dynamic bitrate is on and already lowers the bitrate when needed.");
	}
	OBSOutputAutoRelease out = obs_frontend_get_streaming_output();
	OBSEncoder enc = out ? obs_output_get_video_encoder(out) : nullptr;
	if (!enc) {
		return why("The stream has no video encoder yet.");
	}
	if (!(obs_encoder_get_caps(enc) & OBS_ENCODER_CAP_DYN_BITRATE)) {
		return why("The stream's encoder cannot change its bitrate while live.");
	}
	OBSDataAutoRelease s = obs_encoder_get_settings(enc);
	const char *rc = s ? obs_data_get_string(s, "rate_control") : "";
	const int64_t kbps = s ? obs_data_get_int(s, "bitrate") : 0;
	if (!bitrateControlled(rc ? rc : "")) {
		return why("The stream's encoder does not use a set bitrate.");
	}
	const auto next = lowerBitrate10(kbps);
	if (!next) {
		return why("The bitrate is already as low as this fix goes.");
	}
	if (detail) {
		*detail = bitrateDetail(kbps, *next, recordingSharesEncoder(enc));
	}
	if (current) {
		*current = kbps;
	}
	return true;
}

bool FixManager::applyBitrate(std::string &message)
{
	int64_t kbps = 0;
	if (!bitrateAvailable(&message, &kbps)) {
		return false;
	}
	OBSOutputAutoRelease out = obs_frontend_get_streaming_output();
	OBSEncoder enc = out ? obs_output_get_video_encoder(out) : nullptr;
	const auto next = lowerBitrate10(kbps);
	if (!enc || !next) {
		return false;
	}
	OBSWeakEncoderAutoRelease weak = obs_encoder_get_weak_encoder(enc);
	bitrate_ = BitrateApplied{OBSWeakEncoder(weak.Get()), kbps, *next};
	OBSDataAutoRelease d = obs_data_create();
	obs_data_set_int(d, "bitrate", *next);
	obs_encoder_update(enc, d);
	message = bitrateAppliedMessage(kbps, *next, recordingSharesEncoder(enc));
	return true;
}

bool FixManager::revertBitrate(std::string &message)
{
	if (!bitrate_) {
		message = "Nothing to undo.";
		return false;
	}
	const BitrateApplied b = *bitrate_;
	bitrate_.reset();
	OBSEncoderAutoRelease enc = obs_weak_encoder_get_encoder(b.encoder);
	if (!enc || !obs_encoder_active(enc)) {
		message = "The stream has ended; OBS uses the profile's bitrate next time.";
		return true;
	}
	OBSDataAutoRelease s = obs_encoder_get_settings(enc);
	if (!s || obs_data_get_int(s, "bitrate") != b.applied) {
		message = "The bitrate was changed since, so it was left as it is.";
		return true;
	}
	OBSDataAutoRelease d = obs_data_create();
	obs_data_set_int(d, "bitrate", b.original);
	obs_encoder_update(enc, d);
	message = "The stream bitrate is back to " + std::to_string(b.original) + " kbps.";
	return true;
}

// ---- hide_optional_sources --------------------------------------------------------------------------------------------

bool FixManager::applyHide(std::string &message)
{
	const std::vector<ItemRef> changed = hideItems(visibleOptionalItems());
	if (changed.empty()) {
		message = "No visible optional source to hide.";
		return false;
	}
	hidden_ = changed;
	message = "Hid " + std::to_string(changed.size()) + " optional item(s).";
	return true;
}

bool FixManager::revertHide(std::string &message)
{
	const size_t shown = showItems(hidden_).size();
	hidden_.clear();
	message = "Showed " + std::to_string(shown) + " optional item(s) again.";
	return true;
}

// ---- browser_fps_cap --------------------------------------------------------------------------------------------------

std::vector<FixManager::BrowserApplied> FixManager::browserPlan() const
{
	std::vector<BrowserApplied> plan;
	const double fps = obsFps();
	for (const OBSSource &source : browserSources()) {
		const char *uuid = obs_source_get_uuid(source);
		if (!uuid || !safeUuid(uuid)) {
			continue;
		}
		const BrowserFps cur = readBrowser(source);
		if (const auto capped = browserCap(cur, fps)) {
			plan.push_back({uuid, cur, *capped});
		}
	}
	return plan;
}

bool FixManager::applyBrowser(std::string &message)
{
	std::vector<BrowserApplied> plan = browserPlan();
	if (plan.empty()) {
		message = "No browser source to change.";
		return false;
	}
	for (const BrowserApplied &b : plan) {
		OBSSourceAutoRelease source = obs_get_source_by_uuid(b.uuid.c_str());
		if (source) {
			writeBrowser(source, b.applied);
		}
	}
	browsers_ = std::move(plan);
	message = "Capped " + std::to_string(browsers_.size()) + " browser source(s) at 30 fps.";
	return true;
}

bool FixManager::revertBrowser(std::string &message)
{
	size_t restored = 0;
	for (const BrowserApplied &b : browsers_) {
		OBSSourceAutoRelease source = obs_get_source_by_uuid(b.uuid.c_str());
		// Only a source still at the values the fix set: a source the person changed since is left alone.
		if (source && readBrowser(source) == b.applied) {
			writeBrowser(source, b.original);
			++restored;
		}
	}
	browsers_.clear();
	message = "Restored " + std::to_string(restored) + " browser source(s).";
	return true;
}

// ---- The collection journal (hide_optional_sources, browser_fps_cap) --------------------------------------------------

void FixManager::saveCallback(obs_data_t *data, bool saving, void *priv)
{
	try {
		auto *self = static_cast<FixManager *>(priv);
		if (!data || !self) {
			return;
		}
		if (saving) {
			self->saveJournal(data);
		} else {
			self->revertJournal(data);
		}
	} catch (...) {
		blog(LOG_WARNING, "[performance-guard] the scene collection's fix record could not be %s",
		     saving ? "saved" : "read");
	}
}

void FixManager::saveJournal(obs_data_t *data) const
{
	if (hidden_.empty() && browsers_.empty()) {
		obs_data_erase(data, kModuleKey);
		return;
	}
	OBSDataAutoRelease j = obs_data_create();
	obs_data_set_int(j, "version", 1);
	OBSDataArrayAutoRelease hidden = obs_data_array_create();
	for (const ItemRef &r : hidden_) {
		OBSDataAutoRelease o = obs_data_create();
		obs_data_set_string(o, "parent", r.parentUuid.c_str());
		obs_data_set_int(o, "item", r.itemId);
		obs_data_array_push_back(hidden, o);
	}
	obs_data_set_array(j, "hidden", hidden);
	OBSDataArrayAutoRelease browsers = obs_data_array_create();
	for (const BrowserApplied &b : browsers_) {
		OBSDataAutoRelease o = obs_data_create();
		obs_data_set_string(o, "uuid", b.uuid.c_str());
		obs_data_set_bool(o, "fpsCustom", b.original.fpsCustom);
		obs_data_set_int(o, "fps", b.original.fps);
		obs_data_set_bool(o, "shutdown", b.original.shutdown);
		obs_data_set_bool(o, "cappedFpsCustom", b.applied.fpsCustom);
		obs_data_set_int(o, "cappedFps", b.applied.fps);
		obs_data_set_bool(o, "cappedShutdown", b.applied.shutdown);
		obs_data_array_push_back(browsers, o);
	}
	obs_data_set_array(j, "browsers", browsers);
	obs_data_set_obj(data, kModuleKey, j);
}

// The collection was saved while fixes were applied (exit or crash): undo them now. The record comes from a file on
// disk, so every field is checked and the counts are capped.
void FixManager::revertJournal(obs_data_t *data)
{
	OBSDataAutoRelease j = obs_data_get_obj(data, kModuleKey);
	if (!j) {
		return;
	}
	std::vector<ItemRef> hidden;
	std::vector<BrowserApplied> browsers;
	OBSDataArrayAutoRelease h = obs_data_get_array(j, "hidden");
	const size_t hn = h ? std::min(obs_data_array_count(h), kMaxOptionalItems) : 0;
	for (size_t i = 0; i < hn; ++i) {
		OBSDataAutoRelease o = obs_data_array_item(h, i);
		const char *parent = o ? obs_data_get_string(o, "parent") : nullptr;
		const int64_t item = o ? obs_data_get_int(o, "item") : 0;
		if (parent && safeUuid(parent) && item > 0) {
			hidden.push_back({parent, item});
		}
	}
	OBSDataArrayAutoRelease b = obs_data_get_array(j, "browsers");
	const size_t bn = b ? std::min(obs_data_array_count(b), kMaxBrowsers) : 0;
	auto okFps = [](int64_t fps) {
		return fps >= 1 && fps <= 1000;
	};
	for (size_t i = 0; i < bn; ++i) {
		OBSDataAutoRelease o = obs_data_array_item(b, i);
		const char *uuid = o ? obs_data_get_string(o, "uuid") : nullptr;
		if (!uuid || !safeUuid(uuid)) {
			continue;
		}
		BrowserApplied rec;
		rec.uuid = uuid;
		rec.original = {obs_data_get_bool(o, "fpsCustom"), obs_data_get_int(o, "fps"),
				obs_data_get_bool(o, "shutdown")};
		rec.applied = {obs_data_get_bool(o, "cappedFpsCustom"), obs_data_get_int(o, "cappedFps"),
			       obs_data_get_bool(o, "cappedShutdown")};
		if (okFps(rec.original.fps) && okFps(rec.applied.fps)) {
			browsers.push_back(std::move(rec));
		}
	}
	obs_data_erase(data, kModuleKey);
	if (hidden.empty() && browsers.empty()) {
		return;
	}
	// After the load has finished (the scene items are all there and OBS is not inside its load any more).
	QMetaObject::invokeMethod(
		qApp,
		[this, hidden = std::move(hidden), browsers = std::move(browsers)]() {
			try {
				const size_t shown = showItems(hidden).size();
				size_t restored = 0;
				for (const BrowserApplied &rec : browsers) {
					OBSSourceAutoRelease source = obs_get_source_by_uuid(rec.uuid.c_str());
					if (source && readBrowser(source) == rec.applied) {
						writeBrowser(source, rec.original);
						++restored;
					}
				}
				blog(LOG_INFO,
				     "[performance-guard] undid the fixes saved with this scene collection: %zu item(s) "
				     "shown, %zu browser source(s) restored",
				     shown, restored);
				notify();
			} catch (...) {
				blog(LOG_WARNING,
				     "[performance-guard] could not undo the fixes saved with the collection");
			}
		},
		Qt::QueuedConnection);
}

// ---- switch_encoder, lower_output_res, lower_fps (the profile journal) -------------------------------------------------

std::optional<std::vector<FixManager::ConfigChange>> FixManager::profilePlan(FixId fix, std::string *detail) const
{
	auto why = [&](std::string text) -> std::optional<std::vector<ConfigChange>> {
		if (detail) {
			*detail = std::move(text);
		}
		return std::nullopt;
	};
	config_t *cfg = obs_frontend_get_profile_config();
	if (!cfg) {
		return why("No profile is loaded.");
	}
	switch (fix) {
	case FixId::SwitchEncoder: {
		if (!recommendation_) {
			return why("The PC check has not finished yet.");
		}
		const Encoder rec = recommendation_->encoder;
		if (!isHardware(rec)) {
			return why("This PC has no hardware H.264 encoder to switch to.");
		}
		const char *mode = config_get_string(cfg, "Output", "Mode");
		const bool adv = mode && astrcmpi(mode, "Advanced") == 0;
		const char *section = adv ? "AdvOut" : "SimpleOutput";
		const char *key = adv ? "Encoder" : "StreamEncoder";
		const std::string current = cfgString(cfg, section, key);
		std::vector<std::string> ids;
		if (adv) {
			const char *id = nullptr;
			for (size_t i = 0; i < 512 && obs_enum_encoder_types(i, &id); ++i) {
				if (id) {
					ids.emplace_back(id);
				}
			}
		}
		const auto target = switchEncoderTarget(adv, current, rec, ids);
		if (!target) {
			return why(current == "x264" || current == "x264_lowcpu" || current == "obs_x264"
					   ? "The graphics card's H.264 encoder is not available in this OBS build."
					   : "The stream already uses a hardware encoder.");
		}
		if (detail) {
			*detail = std::string("x264 -> ") + encoderDisplayName(rec) + ".";
		}
		return std::vector<ConfigChange>{{section, key, *target}};
	}
	case FixId::LowerOutputRes: {
		const Resolution base{static_cast<uint32_t>(config_get_uint(cfg, "Video", "BaseCX")),
				      static_cast<uint32_t>(config_get_uint(cfg, "Video", "BaseCY"))};
		const Resolution out{static_cast<uint32_t>(config_get_uint(cfg, "Video", "OutputCX")),
				     static_cast<uint32_t>(config_get_uint(cfg, "Video", "OutputCY"))};
		const auto target = lowerOutputResolution(base, out);
		if (!target) {
			return why("The output is already 720p or smaller.");
		}
		if (detail) {
			*detail =
				resText(out.width, out.height) + " -> " + resText(target->width, target->height) + ".";
		}
		return std::vector<ConfigChange>{{"Video", "OutputCX", std::to_string(target->width)},
						 {"Video", "OutputCY", std::to_string(target->height)}};
	}
	case FixId::LowerFps: {
		obs_video_info ovi{};
		if (!obs_get_video_info(&ovi)) {
			return why("The video settings could not be read.");
		}
		const auto target = lowerFps({ovi.fps_num, ovi.fps_den});
		if (!target) {
			return why("The frame rate is already 30 or lower.");
		}
		if (detail) {
			*detail = fpsText(ovi.fps_num, ovi.fps_den) + " -> " + fpsText(target->num, target->den) +
				  " frames a second.";
		}
		return std::vector<ConfigChange>{{"Video", "FPSType", "2"},
						 {"Video", "FPSNum", std::to_string(target->num)},
						 {"Video", "FPSDen", std::to_string(target->den)}};
	}
	default:
		return why("");
	}
}

bool FixManager::profileApplied(FixId fix) const
{
	config_t *cfg = obs_frontend_get_profile_config();
	const auto j = readJournal(cfg, fix);
	return j && journalStillApplied(cfg, *j);
}

void FixManager::dropStaleProfileJournals()
{
	config_t *cfg = obs_frontend_get_profile_config();
	if (!cfg) {
		return;
	}
	bool dropped = false;
	for (FixId fix : {FixId::SwitchEncoder, FixId::LowerOutputRes, FixId::LowerFps}) {
		const auto j = readJournal(cfg, fix);
		if (j && !journalStillApplied(cfg, *j)) {
			eraseJournal(cfg, fix);
			dropped = true;
			blog(LOG_INFO,
			     "[performance-guard] fix %s: the setting was changed since; its undo record was dropped",
			     fixId(fix));
		}
	}
	if (dropped) {
		config_save_safe(cfg, "tmp", nullptr);
	}
}

bool FixManager::applyProfile(FixId fix, std::string &message)
{
	config_t *cfg = obs_frontend_get_profile_config();
	const auto plan = profilePlan(fix, &message);
	if (!cfg || !plan) {
		return false;
	}
	if (outputsBusyForReset()) {
		message = kAvailableAfterStop;
		return false;
	}
	// The originals go into the same file, in the same save, as the change.
	eraseJournal(cfg, fix);
	int i = 0;
	for (const ConfigChange &c : *plan) {
		const bool had = config_has_user_value(cfg, c.section.c_str(), c.key.c_str());
		config_set_string(cfg, kJournal, jkey(fix, i, "s").c_str(), c.section.c_str());
		config_set_string(cfg, kJournal, jkey(fix, i, "k").c_str(), c.key.c_str());
		config_set_string(cfg, kJournal, jkey(fix, i, "orig").c_str(),
				  cfgString(cfg, c.section.c_str(), c.key.c_str()).c_str());
		config_set_string(cfg, kJournal, jkey(fix, i, "new").c_str(), c.value.c_str());
		config_set_bool(cfg, kJournal, jkey(fix, i, "had").c_str(), had);
		config_set_string(cfg, c.section.c_str(), c.key.c_str(), c.value.c_str());
		++i;
	}
	config_set_int(cfg, kJournal, jcount(fix).c_str(), i);
	config_save_safe(cfg, "tmp", nullptr);

	if (fix == FixId::SwitchEncoder) {
		message = resetOutputs()
				  ? "The stream now uses the graphics card's encoder."
				  : "Saved. CertiFried Studio uses the graphics card's encoder from its next start.";
		return true;
	}
	obs_frontend_reset_video();
	obs_video_info ovi{};
	bool took = obs_get_video_info(&ovi);
	if (took && fix == FixId::LowerOutputRes) {
		took = std::to_string(ovi.output_width) == (*plan)[0].value &&
		       std::to_string(ovi.output_height) == (*plan)[1].value;
	}
	if (took && fix == FixId::LowerFps) {
		took = std::to_string(ovi.fps_num) == (*plan)[1].value &&
		       std::to_string(ovi.fps_den) == (*plan)[2].value;
	}
	if (!took) {
		std::string ignored;
		revertProfile(fix, ignored);
		message = "OBS could not use the new setting, so nothing was changed.";
		return false;
	}
	resetOutputs();
	message = fix == FixId::LowerOutputRes ? "The output resolution is one step lower."
					       : "The frame rate is lower.";
	return true;
}

bool FixManager::revertProfile(FixId fix, std::string &message)
{
	config_t *cfg = obs_frontend_get_profile_config();
	std::optional<std::vector<JournalEntry>> j;
	if (cfg) {
		j = readJournal(cfg, fix);
	}
	if (!j) {
		message = "Nothing to undo.";
		return false;
	}
	if (outputsBusyForReset()) {
		message = kAvailableAfterStop;
		return false;
	}
	if (!journalStillApplied(cfg, *j)) {
		eraseJournal(cfg, fix);
		config_save_safe(cfg, "tmp", nullptr);
		message = "The setting was changed since, so it was left as it is.";
		return true;
	}
	for (const JournalEntry &e : *j) {
		if (e.had) {
			config_set_string(cfg, e.section.c_str(), e.key.c_str(), e.original.c_str());
		} else {
			config_remove_value(cfg, e.section.c_str(), e.key.c_str());
		}
	}
	eraseJournal(cfg, fix);
	config_save_safe(cfg, "tmp", nullptr);
	if (fix != FixId::SwitchEncoder) {
		obs_frontend_reset_video();
	}
	resetOutputs();
	message = "Undone: the setting is back to what it was.";
	return true;
}

} // namespace cf::guard
