// app-use: what the app's picture is used for, with real Qt windows on the "minimal" platform (no screen) and a stand-in
// for OBS's display widget (found by its class name, OBSQTDisplay). Hidden in the tray, minimised, the preview switched off
// and the monitors off mean "nobody sees it"; a projector counts like the preview; an output counts from the moment it is
// about to start; every change is told once, and a window that is shown again is seen without waiting for the timer.

#include "services/app-use.hpp"

#include "check.hpp"

#include <QApplication>
#include <QElapsedTimer>
#include <QMainWindow>
#include <QThread>

#include <vector>

// The same class name as OBS's widget, nothing else of it.
class OBSQTDisplay : public QWidget {
	Q_OBJECT
public:
	using QWidget::QWidget;
};

namespace {

struct Fixture {
	QMainWindow main;
	OBSQTDisplay *preview = new OBSQTDisplay(&main);
	bool busy = false;
	std::vector<cf::AppUse::State> told;
	cf::AppUse use{&main, [this] { return busy; }, [this](const cf::AppUse::State &s) { told.push_back(s); }};

	Fixture() { main.setCentralWidget(preview); }
	bool seen()
	{
		use.look();
		return use.state().onScreen;
	}
};

// Runs the event loop until `done` or `ms` pass.
template<class F> bool within(int ms, F done)
{
	QElapsedTimer t;
	t.start();
	while (!done() && t.elapsed() < ms) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
		QThread::msleep(1);
	}
	return done();
}

void trayAndMinimised()
{
	Fixture f;
	CHECK(!f.seen()); // started in the tray: the window was never shown
	CHECK(f.told.empty());
	f.main.show();
	CHECK(f.seen());
	f.main.showMinimized();
	CHECK(!f.seen());
	f.main.showNormal();
	CHECK(f.seen());
	f.main.hide(); // to the tray
	CHECK(!f.seen());
	f.main.show();
	CHECK(f.seen());
	f.preview->hide(); // "Disable preview"
	CHECK(!f.seen());
	CHECK(f.told.size() == 6); // each change once
}

void projector()
{
	Fixture f;
	f.main.show();
	f.main.showMinimized();
	CHECK(!f.seen());
	{
		OBSQTDisplay window; // a projector is a window of its own
		CHECK(!f.seen());
		window.show();
		CHECK(f.seen());
	}
	CHECK(!f.seen()); // closed (and the widget found last is gone)
}

void monitorsOff()
{
	Fixture f;
	f.main.show();
	CHECK(f.seen());
	cf::AppUse::setDisplayOn(false);
	CHECK(!f.seen());
	cf::AppUse::setDisplayOn(true);
	CHECK(f.seen());
}

void goingOut()
{
	Fixture f;
	f.use.look();
	CHECK(!f.use.state().goingOut);
	f.busy = true;
	f.use.look();
	CHECK(f.use.state().goingOut && !f.use.state().onScreen);
	f.busy = false;
	f.use.look();
	CHECK(!f.use.state().goingOut);
	// Announced, not active yet (a stream that connects): it counts at once and is told at once.
	const size_t before = f.told.size();
	f.use.starting();
	CHECK(f.use.state().goingOut && f.told.size() == before + 1);
	f.use.look();
	f.use.look();
	CHECK(f.use.state().goingOut && f.told.size() == before + 1); // told once
}

void byItself()
{
	Fixture f;
	// Shown again: seen after the event, long before the timer would look.
	f.main.show();
	CHECK(within(static_cast<int>(cf::AppUse::kEvery.count()) / 2, [&] { return f.use.state().onScreen; }));
	// An output that starts without any event: the timer sees it.
	f.busy = true;
	CHECK(within(3000, [&] { return f.use.state().goingOut; }));
}

void manyWidgets()
{
	// An app with 5000 widgets and nothing to see: one look stays far below a frame.
	Fixture f;
	QWidget parent;
	for (int i = 0; i < 5000; ++i) {
		new QWidget(&parent);
	}
	QElapsedTimer t;
	t.start();
	constexpr int kLooks = 50;
	for (int i = 0; i < kLooks; ++i) {
		f.use.look();
	}
	const double ms = static_cast<double>(t.nsecsElapsed()) / 1e6 / kLooks;
	std::printf("one look with 5000 widgets: %.3f ms\n", ms);
	CHECK(ms < 20);
}

} // namespace

int main(int argc, char **argv)
{
	QApplication app(argc, argv);
	QApplication::setQuitOnLastWindowClosed(false);
	trayAndMinimised();
	projector();
	monitorsOff();
	goingOut();
	byItself();
	manyWidgets();
	return CHECK_RESULT();
}

#include "app-use-test.moc"
