#include "loopback-http.hpp" // certifried/shared; before <windows.h>

#include "veyra-control.hpp"

#include <obs-module.h>

#include <cstdlib>

namespace cf::veyra {

namespace {

constexpr int kRequestMs = 1000;
constexpr int64_t kRoundMs = 1000;
constexpr int64_t kInfoEveryMs = 5000;
constexpr int64_t kListsEveryMs = 5000;
constexpr int64_t kGuardEveryMs = 5000;
constexpr int64_t kRestartEveryMs = 15000;

// A proc of another plugin (the bridge's, the guard's): its JSON, or "" when it is not there.
std::string callJsonProc(const char *name, const std::string *folder)
{
	proc_handler_t *ph = obs_get_proc_handler();
	if (!ph) {
		return {};
	}
	calldata_t cd;
	calldata_init(&cd);
	if (folder) {
		calldata_set_string(&cd, "folder", folder->c_str());
	}
	std::string out;
	if (proc_handler_call(ph, name, &cd)) {
		const char *json = calldata_string(&cd, "json");
		if (json) {
			const std::size_t len = strnlen(json, 256 * 1024);
			out.assign(json, len);
			// The bridge's answer may hold the control API's token: overwrite it before the buffer is freed. A
			// value of the same size is copied over the old bytes in place (calldata_set_data); a shorter one would
			// leave them behind the new end.
			if (json[len] == '\0') {
				const std::string blank(len, ' ');
				calldata_set_string(&cd, "json", blank.c_str());
			}
		}
	}
	calldata_free(&cd);
	return out;
}

std::string smokeSessionFromEnv()
{
	char *smoke = nullptr, *session = nullptr;
	size_t n = 0;
	std::string out;
	if (_dupenv_s(&smoke, &n, "CF_SMOKE") == 0 && smoke && std::string(smoke) == "1" &&
	    _dupenv_s(&session, &n, "CF_SMOKE_VEYRA_SESSION") == 0 && session && validSession(session)) {
		out = session;
	}
	free(smoke);
	free(session);
	return out;
}

} // namespace

VeyraControl::VeyraControl(std::function<void(const std::string &, uint32_t)> applyText)
	: applyText_(std::move(applyText)), smokeSession_(smokeSessionFromEnv())
{
	thread_ = std::thread([this] { run(); });
}

VeyraControl::~VeyraControl()
{
	stop();
}

int64_t VeyraControl::nowMs() const
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - epoch_).count();
}

void VeyraControl::stop()
{
	std::lock_guard<std::mutex> stopLock(stopMutex_);
	{
		std::lock_guard<std::mutex> lock(mutex_);
		stopping_ = true;
		wake_.notify_all();
	}
	if (thread_.joinable()) {
		thread_.join();
	}
	if (conn_) {
		SecureZeroMemory(conn_->token.data(), conn_->token.size());
		conn_.reset();
	}
}

void VeyraControl::setSettings(const SourceSettings &s)
{
	std::lock_guard<std::mutex> lock(mutex_);
	const bool changed = s.device != settings_.device || s.preset != settings_.preset || s.folder != settings_.folder;
	settings_ = s;
	settings_.stopDelaySeconds = std::max(0, std::min(600, s.stopDelaySeconds));
	if (changed) {
		++settingsVersion_;
	}
	wake_.notify_all();
}

void VeyraControl::setShowing(bool showing)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (showing == showing_) {
		return;
	}
	showing_ = showing;
	if (!showing) {
		hiddenAt_ = nowMs();
	}
	wake_.notify_all();
}

void VeyraControl::setAdapter(const Luid &luid)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (!adapter_ || *adapter_ != luid) {
		adapter_ = luid;
		opener_.reset();
		openerTried_ = false;
		wake_.notify_all();
	}
}

void VeyraControl::setStatusText(const std::string &text, uint32_t height)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (text != wantedText_ || height != wantedHeight_) {
		wantedText_ = text;
		wantedHeight_ = height;
		wake_.notify_all();
	}
}

std::string VeyraControl::session() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (!smokeSession_.empty()) {
		return smokeSession_;
	}
	return currentSession_;
}

std::shared_ptr<FenceOpener> VeyraControl::opener() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return opener_;
}

ChildState VeyraControl::child() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return smokeSession_.empty() ? view_.child : ChildState::Ready;
}

std::string VeyraControl::childText() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return view_.childText;
}

ControlView VeyraControl::view() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return view_;
}

BridgeAnswer VeyraControl::infoNow(const std::string &folder) const
{
	return parseBridgeAnswer(callJsonProc("certifried_veyra_info", &folder));
}

GuardView VeyraControl::guardNow()
{
	return parseGuard(callJsonProc("performance_guard_latest", nullptr));
}

// Worker: true once stop() was asked; checked before every request, so stop() waits for one request at most.
bool VeyraControl::stopping() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return stopping_;
}

// Worker: forget the connection (its token wiped).
void VeyraControl::dropConnection()
{
	if (conn_) {
		SecureZeroMemory(conn_->token.data(), conn_->token.size());
		conn_.reset();
	}
	std::lock_guard<std::mutex> lock(mutex_);
	currentSession_.clear();
	view_.connected = false;
}

void VeyraControl::run()
{
	for (;;) {
		try {
			round();
		} catch (...) {
			blog(LOG_WARNING, "[veyra-source] a control round failed");
		}
		std::unique_lock<std::mutex> lock(mutex_);
		if (stopping_) {
			return;
		}
		wake_.wait_for(lock, std::chrono::milliseconds(kRoundMs));
		if (stopping_) {
			return;
		}
	}
}

void VeyraControl::round()
{
	const int64_t t = nowMs();
	SourceSettings settings;
	uint64_t version = 0;
	bool showing = false, makeOpener = false;
	int64_t hiddenAt = -1;
	std::optional<Luid> adapter;
	std::string text;
	uint32_t height = 0;
	bool applyNeeded = false;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		settings = settings_;
		version = settingsVersion_;
		showing = showing_;
		hiddenAt = hiddenAt_;
		adapter = adapter_;
		makeOpener = adapter_ && !opener_ && !openerTried_;
		if (makeOpener) {
			openerTried_ = true;
		}
		if (wantedText_ != appliedText_ || wantedHeight_ != appliedHeight_) {
			applyNeeded = true;
			text = wantedText_;
			height = wantedHeight_;
			appliedText_ = wantedText_;
			appliedHeight_ = wantedHeight_;
		}
	}
	if (applyNeeded && applyText_) {
		applyText_(text, height);
	}
	if (makeOpener && adapter) {
		auto opener = makeFenceOpener(*adapter);
		if (!opener) {
			blog(LOG_WARNING, "[veyra-source] Direct3D 12 is not available on OBS's graphics card; Veyra cannot be shown");
		}
		std::lock_guard<std::mutex> lock(mutex_);
		if (adapter_ && *adapter_ == *adapter) {
			opener_ = std::move(opener);
		}
	}
	if (t - lastGuard_ >= kGuardEveryMs) {
		lastGuard_ = t;
		const GuardView g = guardNow();
		std::lock_guard<std::mutex> lock(mutex_);
		view_.guard = g;
	}
	if (!smokeSession_.empty()) {
		return; // the smoke test's producer: no bridge, no control API
	}

	const bool runWanted = showing || settings.keepRunning;
	const bool inStopDelay = !runWanted && hiddenAt >= 0 && t - hiddenAt < int64_t(settings.stopDelaySeconds) * 1000;
	const bool wanted = runWanted || inStopDelay;

	// The bridge.
	BridgeAnswer bridge;
	bool asked = false;
	if (wanted) {
		std::string json = callJsonProc("certifried_veyra_ensure", &settings.folder);
		bridge = parseBridgeAnswer(json);
		SecureZeroMemory(json.data(), json.size());
		asked = true;
	} else if (t - lastInfo_ >= kInfoEveryMs) {
		lastInfo_ = t;
		bridge = parseBridgeAnswer(callJsonProc("certifried_veyra_info", &settings.folder));
		asked = true;
	}
	if (asked) {
		std::optional<Connection> next;
		if (bridge.state == ChildState::Ready) {
			next = Connection{bridge.port, bridge.session, bridge.token};
		}
		const bool newSession = next && (!conn_ || conn_->session != next->session || conn_->port != next->port);
		if (bridge.state != ChildState::Ready && wanted) {
			dropConnection();
		}
		if (newSession) {
			conn_ = next;
			started_ = false;
			stopped_ = false;
			sentDevice_.clear();
			sentPreset_.clear();
			lastStart_ = -1000000;
		} else if (next && conn_) {
			conn_->token = next->token;
		}
		if (!bridge.token.empty()) {
			SecureZeroMemory(bridge.token.data(), bridge.token.size());
		}
		std::lock_guard<std::mutex> lock(mutex_);
		view_.child = bridge.state == ChildState::Ready ? ChildState::Ready : bridge.state;
		view_.childText = bridge.text;
		view_.install = bridge.install;
		view_.connected = conn_.has_value();
		currentSession_ = conn_ ? conn_->session : std::string();
		if (!conn_) {
			view_.status.reset();
		}
	}
	if (!conn_) {
		return;
	}
	const Connection c = *conn_;
	if (stopping()) {
		return;
	}

	// What headless Veyra is doing.
	const cf_http::Response st = cf_http::request(c.port, "GET", "/status", c.token, nullptr, kRequestMs);
	if (st.answered && (st.status == 401 || st.status == 403)) {
		blog(LOG_WARNING, "[veyra-source] headless Veyra refused the connection (%d); asking the bridge again",
		     st.status);
		dropConnection();
		return;
	}
	std::optional<VeyraStatus> status;
	if (st.answered && st.status == 200) {
		status = parseStatus(st.body);
	}

	std::string refused;
	bool haveRefusal = false;
	if (stopping()) {
		return;
	}
	if (runWanted) {
		const bool settingsChanged = started_ && startedVersion_ != version;
		const bool deviceChanged = settingsChanged && settings.device != sentDevice_;
		const bool presetOnly = settingsChanged && !deviceChanged && settings.preset != sentPreset_;
		const bool idleAgain = started_ && status &&
				       (status->state == VeyraState::Idle ||
					(status->state == VeyraState::Error && status->errorCode != "runtime_missing")) &&
				       t - lastStart_ >= kRestartEveryMs;
		if (presetOnly && !settings.preset.empty() && status && status->state == VeyraState::Running) {
			const std::string body = presetBody(settings.preset);
			const cf_http::Response r = cf_http::request(c.port, "POST", "/preset", c.token, &body, kRequestMs);
			if (r.answered) {
				startedVersion_ = version;
				sentPreset_ = settings.preset;
				const StartAnswer a = classifyStart(true, r.status, r.body);
				haveRefusal = true;
				refused = a.outcome == StartOutcome::Refused ? (a.message.empty() ? a.code : a.message) : "";
			}
		} else if (!started_ && !stopped_ && settings.device.empty() && settings.preset.empty() && status &&
			   (status->state == VeyraState::Starting || status->state == VeyraState::Running ||
			    status->state == VeyraState::DeviceBusy)) {
			// Right after launch Veyra resumes its last capture by itself (autoResume), or waits for its window to
			// close: with nothing chosen here that is already what this source asks for, so it is not restarted.
			started_ = true;
			startedVersion_ = version;
			sentDevice_.clear();
			sentPreset_.clear();
			lastStart_ = t;
		} else if (!started_ || settingsChanged || idleAgain || stopped_) {
			const std::string body = startBody(settings.device, settings.preset);
			const cf_http::Response r = cf_http::request(c.port, "POST", "/start", c.token, &body, kRequestMs);
			const StartAnswer a = classifyStart(r.answered, r.status, r.body);
			lastStart_ = t;
			switch (a.outcome) {
			case StartOutcome::Accepted:
			case StartOutcome::Refused:
			case StartOutcome::RuntimeMissing:
				started_ = true;
				stopped_ = false;
				startedVersion_ = version;
				sentDevice_ = settings.device;
				sentPreset_ = settings.preset;
				haveRefusal = true;
				refused = a.outcome == StartOutcome::Refused ? (a.message.empty() ? a.code : a.message) : "";
				if (a.outcome == StartOutcome::Refused) {
					blog(LOG_INFO, "[veyra-source] Veyra did not start: %s", a.code.c_str());
				}
				break;
			case StartOutcome::AuthFailed:
				dropConnection();
				return;
			case StartOutcome::Retry:
				break; // busy or no answer: the next round
			}
		}
	} else if (!inStopDelay && started_ && !stopped_) {
		// Hidden for longer than the stop delay: the capture stops; the process stays for a fast resume.
		const std::string empty;
		const cf_http::Response r = cf_http::request(c.port, "POST", "/stop", c.token, &empty, kRequestMs);
		if (r.answered && r.status == 200) {
			stopped_ = true;
			started_ = false;
		}
	}

	DeviceList devices;
	std::optional<std::vector<std::string>> presets;
	bool lists = false;
	if (t - lastLists_ >= kListsEveryMs && !stopping()) {
		lastLists_ = t;
		lists = true;
		const cf_http::Response d = cf_http::request(c.port, "GET", "/devices", c.token, nullptr, kRequestMs);
		if (d.answered && d.status == 200) {
			if (auto parsed = parseDevices(d.body)) {
				devices = std::move(*parsed);
			}
		}
		const cf_http::Response p = stopping() ? cf_http::Response{}
						      : cf_http::request(c.port, "GET", "/presets", c.token, nullptr, kRequestMs);
		if (p.answered && p.status == 200) {
			presets = parsePresets(p.body);
		}
	}
	std::lock_guard<std::mutex> lock(mutex_);
	if (status) {
		view_.status = status;
	}
	if (haveRefusal) {
		view_.refused = refused;
	}
	if (lists) {
		if (!devices.devices.empty() || !devices.stale) {
			view_.devices = std::move(devices);
		}
		if (presets) {
			view_.presets = std::move(*presets);
		}
	}
}

} // namespace cf::veyra
