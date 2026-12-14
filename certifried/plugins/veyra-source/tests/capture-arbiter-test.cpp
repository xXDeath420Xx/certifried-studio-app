// capture-arbiter (Task 5.4 fix round 1, review I1): two or more Veyra sources share one capture. A hidden source never
// stops a capture another source shows or keeps; all hidden gives exactly one /stop after the last delay; keep-running
// holds it; different settings follow "the first holder owns it" with no restart ping-pong; scene switches back and
// forth never restart it.

#include "capture-arbiter.hpp"

#include "check.hpp"

#include <string>

using namespace cf::veyra;
using Kind = CapturePlan::Kind;

namespace {

const std::string kSession = "0123456789abcdef";

VeyraStatus status(VeyraState s, const std::string &code = "")
{
	VeyraStatus v;
	v.state = s;
	v.errorCode = code;
	return v;
}

SourceWant shown(const std::string &device = "", const std::string &preset = "")
{
	SourceWant w;
	w.showing = true;
	w.device = device;
	w.preset = preset;
	return w;
}

SourceWant hidden(int64_t at, const std::string &device = "", const std::string &preset = "")
{
	SourceWant w = shown(device, preset);
	w.showing = false;
	w.hiddenAt = at;
	return w;
}

StartAnswer accepted()
{
	StartAnswer a;
	a.outcome = StartOutcome::Accepted;
	return a;
}

// One worker round: asks, and if told to send something, "sends" it with a good answer.
CapturePlan round(CaptureArbiter &a, int id, int64_t t, const std::optional<VeyraStatus> &st)
{
	const CapturePlan p = a.next(id, kSession, st, t);
	if (p.kind != Kind::Nothing) {
		a.done(id, p, true, p.kind == Kind::Start ? 202 : 200, accepted(), t);
	}
	return p;
}

void sceneSwitch()
{
	CaptureArbiter a;
	const int A = a.add(), B = a.add();
	a.update(A, shown());
	CHECK(round(a, A, 0, status(VeyraState::Idle)).kind == Kind::Start);
	CHECK(round(a, B, 0, status(VeyraState::Starting)).kind == Kind::Nothing); // B is hidden: holds nothing
	// Game -> Chat: A hidden, B shown.
	a.update(A, hidden(1000));
	a.update(B, shown());
	for (int64_t t = 1000; t <= 40000; t += 1000) {
		CHECK(round(a, A, t, status(VeyraState::Running)).kind == Kind::Nothing);
		CHECK(round(a, B, t, status(VeyraState::Running)).kind == Kind::Nothing); // no /stop, no restart
	}
	CHECK(!a.holds(A, 40000) && a.holds(B, 40000) && a.owner(B, 40000));
	// Back to Game and forth again: never a /start or /stop while one of them is shown.
	a.update(A, shown());
	a.update(B, hidden(41000));
	for (int64_t t = 41000; t <= 80000; t += 1000) {
		CHECK(round(a, B, t, status(VeyraState::Running)).kind == Kind::Nothing);
		CHECK(round(a, A, t, status(VeyraState::Running)).kind == Kind::Nothing);
	}
}

void allHidden()
{
	CaptureArbiter a;
	const int A = a.add(), B = a.add();
	a.update(A, shown());
	a.update(B, shown());
	CHECK(round(a, A, 0, status(VeyraState::Idle)).kind == Kind::Start);
	CHECK(round(a, B, 0, status(VeyraState::Starting)).kind == Kind::Nothing);
	a.update(A, hidden(1000));
	a.update(B, hidden(5000));
	int stops = 0;
	for (int64_t t = 1000; t < 15000; t += 500) { // B's delay ends at 15000
		stops += round(a, A, t, status(VeyraState::Running)).kind == Kind::Stop;
		stops += round(a, B, t, status(VeyraState::Running)).kind == Kind::Stop;
	}
	CHECK(stops == 0);
	for (int64_t t = 15000; t < 30000; t += 500) {
		stops += round(a, A, t, status(VeyraState::Running)).kind == Kind::Stop;
		stops += round(a, B, t, status(VeyraState::Idle)).kind == Kind::Stop;
	}
	CHECK(stops == 1);
	// Shown again: one /start.
	a.update(B, shown());
	CHECK(round(a, B, 31000, status(VeyraState::Idle)).kind == Kind::Start);
	CHECK(round(a, B, 32000, status(VeyraState::Starting)).kind == Kind::Nothing);
}

void keepRunning()
{
	CaptureArbiter a;
	const int A = a.add(), B = a.add();
	SourceWant keep = hidden(-1);
	keep.keepRunning = true;
	a.update(A, keep); // never shown, kept running: starts Veyra with the app
	CHECK(a.holds(A, 0));
	CHECK(round(a, A, 0, status(VeyraState::Idle)).kind == Kind::Start);
	a.update(B, shown());
	a.update(B, hidden(2000));
	for (int64_t t = 2000; t < 60000; t += 1000) {
		CHECK(round(a, B, t, status(VeyraState::Running)).kind == Kind::Nothing);
		CHECK(round(a, A, t, status(VeyraState::Running)).kind == Kind::Nothing);
	}
	// Keep-running off and hidden: one /stop after its delay.
	SourceWant off = hidden(60000);
	a.update(A, off);
	int stops = 0;
	for (int64_t t = 60000; t < 80000; t += 1000) {
		stops += round(a, A, t, status(VeyraState::Running)).kind == Kind::Stop;
		stops += round(a, B, t, status(VeyraState::Running)).kind == Kind::Stop;
	}
	CHECK(stops == 1);
}

void conflictingSettings()
{
	CaptureArbiter a;
	const int A = a.add(), B = a.add();
	a.update(A, shown("cam", "Default"));
	CapturePlan p = round(a, A, 0, status(VeyraState::Idle));
	CHECK(p.kind == Kind::Start && p.device == "cam" && p.preset == "Default");
	// B shown too, with other settings: A (first holder) owns it; B sends nothing and says so.
	a.update(B, shown("usb2", "Shooter"));
	for (int64_t t = 1000; t < 30000; t += 1000) {
		CHECK(round(a, B, t, status(VeyraState::Running)).kind == Kind::Nothing);
		CHECK(round(a, A, t, status(VeyraState::Running)).kind == Kind::Nothing);
	}
	CHECK(a.owner(A, 30000) && !a.owner(B, 30000));
	CHECK(!a.sharedNote(B, 30000).empty());
	CHECK(a.sharedNote(A, 30000).empty());
	// A hidden: it still owns it during its delay; then B owns it and its settings apply with exactly one /start.
	a.update(A, hidden(30000, "cam", "Default"));
	int starts = 0;
	for (int64_t t = 30000; t < 40000; t += 500) {
		starts += round(a, B, t, status(VeyraState::Running)).kind == Kind::Start;
	}
	CHECK(starts == 0);
	for (int64_t t = 40000; t < 70000; t += 500) {
		p = round(a, B, t, status(VeyraState::Running));
		if (p.kind == Kind::Start) {
			++starts;
			CHECK(p.device == "usb2" && p.preset == "Shooter");
		}
		CHECK(round(a, A, t, status(VeyraState::Running)).kind == Kind::Nothing);
	}
	CHECK(starts == 1);
	CHECK(a.sharedNote(B, 70000).empty());
	// A shown again: B owns it now; A shows B's capture, nothing restarts.
	a.update(A, shown("cam", "Default"));
	for (int64_t t = 70000; t < 100000; t += 1000) {
		CHECK(round(a, A, t, status(VeyraState::Running)).kind == Kind::Nothing);
		CHECK(round(a, B, t, status(VeyraState::Running)).kind == Kind::Nothing);
	}
	CHECK(!a.sharedNote(A, 100000).empty());
	// A preset-only change by the owner while running: one /preset, no /start.
	a.update(B, shown("usb2", "Night"));
	p = round(a, B, 100000, status(VeyraState::Running));
	CHECK(p.kind == Kind::Preset && p.preset == "Night");
	CHECK(round(a, B, 101000, status(VeyraState::Running)).kind == Kind::Nothing);
}

void autoResumeAndRetry()
{
	CaptureArbiter a;
	const int A = a.add();
	a.update(A, shown());
	// Veyra resumed by itself and nothing is chosen: left alone.
	CHECK(round(a, A, 0, status(VeyraState::Starting)).kind == Kind::Nothing);
	CHECK(round(a, A, 1000, status(VeyraState::Running)).kind == Kind::Nothing);
	// The capture ended by itself: started again, at most every 15 s.
	CHECK(round(a, A, 2000, status(VeyraState::Idle)).kind == Kind::Start);
	CHECK(round(a, A, 3000, status(VeyraState::Idle)).kind == Kind::Nothing);
	CHECK(round(a, A, 17000, status(VeyraState::Idle)).kind == Kind::Start);
	// No Veyra install: never retried by itself.
	CHECK(round(a, A, 40000, status(VeyraState::Error, "runtime_missing")).kind == Kind::Nothing);
	// One request at a time: a claim blocks the other worker; it lapses after 5 s.
	const int B = a.add();
	a.update(B, shown());
	a.update(A, hidden(50000));
	const CapturePlan claim = a.next(B, kSession, status(VeyraState::Idle), 70000); // B owns it now
	CHECK(claim.kind == Kind::Start);
	CHECK(a.next(B, kSession, status(VeyraState::Idle), 71000).kind == Kind::Nothing); // in flight
	CHECK(a.next(B, kSession, status(VeyraState::Idle), 76000).kind == Kind::Start);   // lapsed
	// A retry answer (busy) does not count as started.
	a.done(B, claim, false, 0, StartAnswer{}, 76000);
	CHECK(a.next(B, kSession, status(VeyraState::Idle), 77000).kind == Kind::Start);
	// A new session starts afresh.
	a.done(B, CapturePlan{Kind::Start, "", ""}, true, 202, accepted(), 77000);
	CHECK(a.next(B, "fedcba9876543210", status(VeyraState::Idle), 78000).kind == Kind::Start);
	// A removed source no longer holds anything.
	a.remove(B);
	CHECK(!a.holds(B, 78000));
}

} // namespace

int main()
{
	sceneSwitch();
	allHidden();
	keepRunning();
	conflictingSettings();
	autoResumeAndRetry();
	return CHECK_RESULT();
}
