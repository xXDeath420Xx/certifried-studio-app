#include "loopback-http.hpp" // certifried/shared; before <windows.h>

#include "veyra-control.hpp"

#include <obs-module.h>

#include <cstdlib>
#include "smoke-gate.hpp" // certifried/shared (final review m9); last: it includes <windows.h>

namespace cf::veyra {

namespace {

constexpr int kRequestMs = 1000;
constexpr int64_t kRoundMs = 1000;
constexpr int64_t kInfoEveryMs = 5000;
constexpr int64_t kListsEveryMs = 5000;
constexpr int64_t kGuardEveryMs = 5000;
// From the first need until the picture is there, for at most kStartingForMs (a Veyra that cannot start is not asked faster).
constexpr int64_t kStartingRoundMs = 150;
constexpr int64_t kStartingForMs = 15000;

// A proc of another plugin (the bridge's, the guard's): its JSON, or "" when it is not there. None takes input.
std::string callJsonProc(const char *name)
{
	proc_handler_t *ph = obs_get_proc_handler();
	if (!ph) {
		return {};
	}
	calldata_t cd;
	calldata_init(&cd);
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

// What the app's picture is used for (the bridge's src/services/app-use.hpp); known = false without the bridge's answer.
AppUse appUseNow()
{
	AppUse use;
	proc_handler_t *ph = obs_get_proc_handler();
	if (!ph) {
		return use;
	}
	calldata_t cd;
	calldata_init(&cd);
	if (proc_handler_call(ph, "certifried_app_use", &cd)) {
		use.known = true;
		use.goingOut = calldata_bool(&cd, "going_out");
		use.onScreen = calldata_bool(&cd, "on_screen");
	}
	calldata_free(&cd);
	return use;
}

std::string smokeSessionFromEnv()
{
	// Final review m9: only in a test copy (CF_SMOKE=1 and the marker file, smoke-gate.hpp).
	if (!cf::smokeAllowed()) {
		return {};
	}
	char *session = nullptr;
	size_t n = 0;
	std::string out;
	if (_dupenv_s(&session, &n, "CF_SMOKE_VEYRA_SESSION") == 0 && session && validSession(session)) {
		out = session;
	}
	free(session);
	return out;
}

} // namespace

VeyraControl::VeyraControl(std::shared_ptr<CaptureArbiter> arbiter,
			   std::function<void(const std::string &, uint32_t)> applyText)
	: arbiter_(std::move(arbiter)), id_(arbiter_->add()), applyText_(std::move(applyText)),
	  smokeSession_(smokeSessionFromEnv())
{
	thread_ = std::thread([this] { run(); });
}

VeyraControl::~VeyraControl()
{
	stop();
}

int64_t VeyraControl::nowMs() const
{
	// One clock for every source: the arbiter compares their times.
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
		.count();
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
	arbiter_->remove(id_); // it holds nothing any more (another worker sends the /stop if nobody else holds it)
	if (conn_) {
		SecureZeroMemory(conn_->token.data(), conn_->token.size());
		conn_.reset();
	}
}

void VeyraControl::setSettings(const SourceSettings &s)
{
	std::lock_guard<std::mutex> lock(mutex_);
	settings_ = s;
	settings_.stopDelaySeconds = std::max(0, std::min(600, s.stopDelaySeconds));
	poked_ = true;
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
	poked_ = true;
	wake_.notify_all();
}

void VeyraControl::setAdapter(const Luid &luid)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (!adapter_ || *adapter_ != luid) {
		adapter_ = luid;
		opener_.reset();
		openerTried_ = false;
		poked_ = true;
		wake_.notify_all();
	}
}

void VeyraControl::setStatusText(const std::string &text, uint32_t height)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (text != wantedText_ || height != wantedHeight_) {
		wantedText_ = text;
		wantedHeight_ = height;
		poked_ = true;
		wake_.notify_all();
	}
}

void VeyraControl::wake()
{
	std::lock_guard<std::mutex> lock(mutex_);
	poked_ = true;
	wake_.notify_all();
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

BridgeAnswer VeyraControl::infoNow() const
{
	return parseBridgeAnswer(callJsonProc("certifried_veyra_info"));
}

GuardView VeyraControl::guardNow()
{
	return parseGuard(callJsonProc("performance_guard_latest"));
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
		{
			std::lock_guard<std::mutex> lock(mutex_);
			poked_ = false; // a change from here on starts another round
		}
		try {
			round();
		} catch (...) {
			blog(LOG_WARNING, "[veyra-source] a control round failed");
		}
		const bool starting = held_ && !there_ && nowMs() - neededAt_ < kStartingForMs;
		std::unique_lock<std::mutex> lock(mutex_);
		if (stopping_) {
			return;
		}
		wake_.wait_for(lock, std::chrono::milliseconds(starting ? kStartingRoundMs : kRoundMs),
			       [this] { return stopping_ || poked_; });
		if (stopping_) {
			return;
		}
	}
}

// Worker: whether this source holds the capture now, and since when it is needed.
void VeyraControl::needed(bool wanted, int64_t t)
{
	if (wanted && !held_) {
		neededAt_ = t;
		there_ = false;
		cold_ = !conn_;
	}
	held_ = wanted;
}

void VeyraControl::round()
{
	const int64_t t = nowMs();
	SourceSettings settings;
	bool showing = false, makeOpener = false;
	int64_t hiddenAt = -1;
	std::optional<Luid> adapter;
	std::string text;
	uint32_t height = 0;
	bool applyNeeded = false;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		settings = settings_;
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

	// One capture for every source (capture-arbiter.hpp): this source holds it while shown, kept running or in its
	// stop delay; only the owner starts it, and the one /stop goes out once nobody holds it.
	SourceWant want;
	want.showing = showing;
	want.keepRunning = settings.keepRunning;
	want.hiddenAt = hiddenAt;
	want.stopDelayMs = int64_t(settings.stopDelaySeconds) * 1000;
	want.device = settings.device;
	want.preset = settings.preset;
	rest_.apply(want, settings.rest, appUseNow(), t);
	if (rest_.resting() != resting_.load()) {
		resting_ = rest_.resting();
		blog(LOG_INFO, "[veyra-source] %s",
		     rest_.resting() ? "nothing is live, recorded or on screen: Veyra rests" : "Veyra is needed again");
	}
	arbiter_->update(id_, want);
	const bool wanted = arbiter_->holds(id_, t);
	needed(wanted, t);

	// The bridge.
	BridgeAnswer bridge;
	bool asked = false;
	if (wanted) {
		std::string json = callJsonProc("certifried_veyra_ensure");
		bridge = parseBridgeAnswer(json);
		SecureZeroMemory(json.data(), json.size());
		asked = true;
	} else if (t - lastInfo_ >= kInfoEveryMs) {
		lastInfo_ = t;
		bridge = parseBridgeAnswer(callJsonProc("certifried_veyra_info"));
		asked = true;
	}
	if (asked) {
		std::optional<Connection> next;
		if (bridge.state == ChildState::Ready) {
			next = Connection{bridge.port, bridge.session, bridge.token};
		}
		const bool newSession = next && (!conn_ || conn_->session != next->session || conn_->port != next->port);
		// While it is not wanted the answer names no connection (ReadyElsewhere); any other one means that the
		// process has gone, and nobody asks a dead port again and again.
		if (bridge.state != ChildState::Ready && (wanted || bridge.state != ChildState::ReadyElsewhere)) {
			dropConnection();
		}
		if (newSession) {
			conn_ = next;
		} else if (next && conn_) {
			conn_->token = next->token;
		}
		if (!bridge.token.empty()) {
			SecureZeroMemory(bridge.token.data(), bridge.token.size());
		}
		std::lock_guard<std::mutex> lock(mutex_);
		view_.child = bridge.state;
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
	if (stopping()) {
		return;
	}
	if (held_ && !there_) {
		if (status && status->state == VeyraState::Running) {
			there_ = true;
			if (cold_) {
				blog(LOG_INFO, "[veyra-source] Veyra's picture was there %lld ms after it was needed",
				     static_cast<long long>(nowMs() - neededAt_));
			}
		} else {
			cold_ = true;
		}
	}

	const CapturePlan plan = arbiter_->next(id_, c.session, status, t);
	switch (plan.kind) {
	case CapturePlan::Kind::Start: {
		const std::string body = startBody(plan.device, plan.preset);
		const cf_http::Response r = cf_http::request(c.port, "POST", "/start", c.token, &body, kRequestMs);
		const StartAnswer a = classifyStart(r.answered, r.status, r.body);
		arbiter_->done(id_, plan, r.answered, r.status, a, t);
		if (a.outcome == StartOutcome::Refused) {
			blog(LOG_INFO, "[veyra-source] Veyra did not start: %s", a.code.c_str());
		}
		if (a.outcome == StartOutcome::AuthFailed) {
			dropConnection();
			return;
		}
		break;
	}
	case CapturePlan::Kind::Preset: {
		const std::string body = presetBody(plan.preset);
		const cf_http::Response r = cf_http::request(c.port, "POST", "/preset", c.token, &body, kRequestMs);
		arbiter_->done(id_, plan, r.answered, r.status, classifyStart(r.answered, r.status, r.body), t);
		break;
	}
	case CapturePlan::Kind::Stop: {
		// Nobody holds it any more: the capture stops; the process stays for a fast resume.
		const std::string empty;
		const cf_http::Response r = cf_http::request(c.port, "POST", "/stop", c.token, &empty, kRequestMs);
		arbiter_->done(id_, plan, r.answered, r.status, StartAnswer{}, t);
		break;
	}
	case CapturePlan::Kind::Nothing:
		break;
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
	view_.refused = arbiter_->refused();
	view_.shared = arbiter_->sharedNote(id_, t);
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
