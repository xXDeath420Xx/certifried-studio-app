// rest-gate: a shown source holds the capture only while the app's picture goes out or can be seen, "Keep Veyra running
// when hidden" only while it goes out, both a minute longer; an app that starts in the tray starts nothing; with the
// setting off, or a bridge that does not say, nothing changes. The last test runs it together with the arbiter: one
// /stop when the rest begins, one /start when it ends.

#include "rest-gate.hpp"

#include "check.hpp"

using namespace cf::veyra;

namespace {

constexpr AppUse kNobody{true, false, false};
constexpr AppUse kOnScreen{true, false, true};
constexpr AppUse kLive{true, true, false};
constexpr AppUse kNotSaid{};

SourceWant want(bool showing, bool keepRunning = false, int64_t stopDelayMs = 10000)
{
	SourceWant w;
	w.showing = showing;
	w.keepRunning = keepRunning;
	w.stopDelayMs = stopDelayMs;
	return w;
}

// What is left of `w` at `t`: {showing, keepRunning}.
struct Left {
	bool showing, keepRunning, resting;
};
Left left(RestGate &g, SourceWant w, const AppUse &use, int64_t t, bool allowed = true)
{
	g.apply(w, allowed, use, t);
	return {w.showing, w.keepRunning, g.resting()};
}

void startInTheTray()
{
	RestGate g;
	// Shown in the program scene and kept running, but the app started in the tray: nothing starts, however long.
	for (int64_t t : {0, 500, 60000, 86400000}) {
		const Left l = left(g, want(true, true), kNobody, t);
		CHECK(!l.showing && !l.keepRunning && l.resting);
	}
	// The window is opened: a shown source starts at once; keep-running alone does not (nothing goes out).
	CHECK(left(g, want(true), kOnScreen, 86400500).showing);
	RestGate h;
	const Left kept = left(h, want(false, true), kOnScreen, 1000);
	CHECK(!kept.keepRunning && kept.resting);
	// Going live from the tray: both count at once.
	CHECK(left(h, want(true), kLive, 2000).showing);
	CHECK(left(h, want(false, true), kLive, 2500).keepRunning);
}

void aMinuteLonger()
{
	RestGate g;
	CHECK(left(g, want(true), kOnScreen, 10000).showing);
	// Minimised: held for a minute, then resting; seen again: held at once.
	CHECK(left(g, want(true), kNobody, 10000 + RestGate::kGraceMs - 1).showing);
	CHECK(!g.resting());
	CHECK(!left(g, want(true), kNobody, 10000 + RestGate::kGraceMs).showing);
	CHECK(g.resting());
	CHECK(left(g, want(true), kOnScreen, 200000).showing);
	CHECK(!g.resting());
	// A longer stop delay of the source's own counts here too; a shorter one does not shorten the minute.
	RestGate h;
	CHECK(left(h, want(true, false, 600000), kOnScreen, 0).showing);
	CHECK(left(h, want(true, false, 600000), kNobody, 599999).showing);
	CHECK(!left(h, want(true, false, 600000), kNobody, 600000).showing);
	RestGate s;
	CHECK(left(s, want(true, false, 0), kOnScreen, 0).showing);
	CHECK(left(s, want(true, false, 0), kNobody, 59000).showing);
}

void keepRunningIsForTheStream()
{
	RestGate g;
	CHECK(left(g, want(false, true), kLive, 0).keepRunning);
	// The stream ended and the window is open: a hidden source is kept for a minute, not for the evening.
	CHECK(left(g, want(false, true), kOnScreen, 59999).keepRunning);
	const Left l = left(g, want(false, true), kOnScreen, 60000);
	CHECK(!l.keepRunning && l.resting);
	// Shown and kept: the shown part goes on while the window is open.
	const Left both = left(g, want(true, true), kOnScreen, 61000);
	CHECK(both.showing && !both.keepRunning && !both.resting);
}

void asBefore()
{
	// The setting off, or a bridge that does not say what the picture is used for: the source's own settings decide.
	for (const AppUse &use : {kNobody, kNotSaid}) {
		const bool allowed = !use.known;
		RestGate g;
		const Left l = left(g, want(true, true), use, 90000, allowed);
		CHECK(l.showing && l.keepRunning && !l.resting);
	}
	// A source that asks for nothing does not rest: it is just hidden.
	RestGate g;
	const Left l = left(g, want(false), kNobody, 5000);
	CHECK(!l.showing && !l.keepRunning && !l.resting);
	// Its own stop delay after it was hidden is not touched.
	SourceWant hidden = want(false);
	hidden.hiddenAt = 4000;
	g.apply(hidden, true, kNobody, 5000);
	CHECK(hidden.hiddenAt == 4000 && hidden.stopDelayMs == 10000);
}

// One worker round against the arbiter, answering what it sends.
CapturePlan::Kind round(CaptureArbiter &a, RestGate &g, int id, const AppUse &use, int64_t t, VeyraState &state)
{
	SourceWant w = want(true);
	g.apply(w, true, use, t);
	a.update(id, w);
	VeyraStatus st;
	st.state = state;
	const CapturePlan p = a.next(id, "0123456789abcdef", st, t);
	if (p.kind == CapturePlan::Kind::Start) {
		StartAnswer ok;
		ok.outcome = StartOutcome::Accepted;
		a.done(id, p, true, 202, ok, t);
		state = VeyraState::Running;
	} else if (p.kind == CapturePlan::Kind::Stop) {
		a.done(id, p, true, 200, {}, t);
		state = VeyraState::Idle;
	}
	return p.kind;
}

void withTheArbiter()
{
	CaptureArbiter a;
	RestGate g;
	const int id = a.add();
	VeyraState state = VeyraState::Idle;
	int starts = 0, stops = 0;
	int64_t stoppedAt = 0, startedAt = 0;
	const auto run = [&](const AppUse &use, int64_t from, int64_t to) {
		for (int64_t t = from; t < to; t += 1000) {
			const auto kind = round(a, g, id, use, t, state);
			if (kind == CapturePlan::Kind::Start) {
				++starts;
				startedAt = t;
			} else if (kind == CapturePlan::Kind::Stop) {
				++stops;
				stoppedAt = t;
			}
		}
	};
	run(kOnScreen, 0, 20000);
	CHECK(starts == 1 && stops == 0);
	run(kNobody, 20000, 600000); // an evening in the tray
	CHECK(starts == 1 && stops == 1);
	CHECK(stoppedAt == 19000 + RestGate::kGraceMs);
	CHECK(!a.holds(id, 599000));
	run(kLive, 600000, 620000); // live from the tray
	CHECK(starts == 2 && stops == 1);
	CHECK(startedAt == 600000);
	run(kNobody, 620000, 650000); // a stream that ends: nothing stops within the minute
	CHECK(starts == 2 && stops == 1);
}

} // namespace

int main()
{
	startInTheTray();
	aMinuteLonger();
	keepRunningIsForTheStream();
	asBefore();
	withTheArbiter();
	return CHECK_RESULT();
}
