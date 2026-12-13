// Task 2.14: the CertiFried server docks take the saved places of the custom browser docks they replace
// (src/docks/dock-place.cpp), against a real QMainWindow and a dock layout saved the way OBS saves it (DockState =
// QMainWindow::saveState, docks keyed by object name). Qt's "minimal" platform: no screen needed.

#include "check.hpp"
#include "docks/dock-place.hpp"
#include "docks/dock-rules.hpp"

#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QDockWidget>
#include <QLabel>
#include <QMainWindow>
#include <QRect>

#include <memory>
#include <string>
#include <vector>

namespace {

struct Window {
	std::unique_ptr<QMainWindow> main = std::make_unique<QMainWindow>();
	Window()
	{
		main->setCentralWidget(new QLabel(QStringLiteral("preview")));
		main->resize(1600, 900);
		main->move(0, 0);
	}
	// As OBS's AddExtraBrowserDock: <title>_extraBrowser, on the right.
	QDockWidget *custom(const char *title)
	{
		auto *dock = new QDockWidget(QString::fromUtf8(title), main.get());
		dock->setObjectName(QString::fromStdString(cf::customDockObjectName(title)));
		dock->setWidget(new QLabel(QString::fromUtf8(title)));
		main->addDockWidget(Qt::RightDockWidgetArea, dock);
		return dock;
	}
	// As obs_frontend_add_dock_by_id (OBSStudioAPI.cpp): added on the right, then hidden and floating.
	QDockWidget *module(const std::string &id, const char *title)
	{
		auto *dock = new QDockWidget(QString::fromUtf8(title), main.get());
		dock->setObjectName(QString::fromStdString(cf::serverDockObjectName(id)));
		dock->setWidget(new QLabel(QString::fromUtf8(title)));
		main->addDockWidget(Qt::RightDockWidgetArea, dock);
		dock->setVisible(false);
		dock->setFloating(true);
		return dock;
	}
};

bool shown(QDockWidget *dock)
{
	return !dock->isHidden() && dock->toggleViewAction()->isChecked();
}

bool tabbedWith(QMainWindow *main, QDockWidget *a, QDockWidget *b)
{
	return main->tabifiedDockWidgets(a).contains(b);
}

const char *kChat = "CertiFried Chat";
const char *kActivity = "CertiFried Activity";
const char *kControls = "CertiFried Controls";
const QRect kFloating(100, 60, 300, 400); // inside the minimal platform's 800 x 600 screen

// The first start: the owner's custom docks (chat and activity in one tab group on the right, activity closed; controls
// floating) and the built-in ones as OBS adds them (hidden, floating). OBS saves this at exit.
QByteArray firstStartLayout()
{
	Window w;
	QDockWidget *chat = w.custom(kChat);
	QDockWidget *activity = w.custom(kActivity);
	QDockWidget *controls = w.custom(kControls);
	w.main->tabifyDockWidget(chat, activity);
	controls->setFloating(true);
	controls->setGeometry(kFloating);
	w.main->show();
	activity->close();
	chat->raise();
	w.module("chat", kChat);
	w.module("activity", kActivity);
	w.module("controls", kControls);
	QApplication::processEvents();
	return w.main->saveState();
}

} // namespace

int main(int argc, char **argv)
{
	qputenv("QT_QPA_PLATFORM", "minimal");
	QApplication app(argc, argv);

	const QByteArray first = firstStartLayout();

	// Where OBS's own restore puts the custom floating dock (on this platform): the place the built-in one must get.
	QRect customFloating;
	{
		Window w;
		QDockWidget *controls = w.custom(kControls);
		CHECK(w.main->restoreState(first));
		w.main->show();
		QApplication::processEvents();
		CHECK(controls->isFloating() && shown(controls));
		customFloating = controls->geometry();
	}

	// The second start: the custom docks were taken out of ExtraBrowserDocks; only the built-in docks exist when OBS
	// restores the layout. Their own saved state is hidden and floating (the reported problem).
	QByteArray second;
	{
		Window w;
		QDockWidget *chat = w.module("chat", kChat);
		QDockWidget *activity = w.module("activity", kActivity);
		QDockWidget *controls = w.module("controls", kControls);
		CHECK(w.main->restoreState(first));
		w.main->show();
		QApplication::processEvents();
		CHECK(chat->isFloating() && !shown(chat)); // what OBS alone gives

		cf::DockMemory memory;
		cf::rememberInherit(memory, "chat", kChat);
		CHECK(cf::inheritDockPlace(w.main.get(), chat, cf::inheritCandidates(memory, "chat", kChat),
					   cf::takenCustomDocks(memory, "chat")) == cf::InheritResult::Inherited);
		CHECK(cf::inheritDockPlace(w.main.get(), activity, cf::inheritCandidates(memory, "activity", kActivity),
					   cf::takenCustomDocks(memory, "activity")) == cf::InheritResult::Inherited);
		CHECK(cf::inheritDockPlace(w.main.get(), controls, cf::inheritCandidates(memory, "controls", kControls),
					   cf::takenCustomDocks(memory, "controls")) == cf::InheritResult::Inherited);
		QApplication::processEvents();

		// the object names are their own again
		CHECK(chat->objectName() == QStringLiteral("certifried-chat"));
		CHECK(activity->objectName() == QStringLiteral("certifried-activity"));
		CHECK(controls->objectName() == QStringLiteral("certifried-controls"));
		// chat and activity: docked on the right in one tab group, chat shown, activity closed as it was
		CHECK(!chat->isFloating());
		CHECK(w.main->dockWidgetArea(chat) == Qt::RightDockWidgetArea);
		CHECK(shown(chat));
		CHECK(!shown(activity));
		// controls: floating where the custom one floated, shown
		CHECK(controls->isFloating());
		CHECK(shown(controls));
		CHECK(controls->geometry() == customFloating);
		// a second try finds no saved place left and changes nothing
		CHECK(cf::inheritDockPlace(w.main.get(), chat, {cf::customDockObjectName(kChat)},
					   {cf::customDockObjectName(kChat)}) == cf::InheritResult::NoPlace);
		CHECK(!chat->isFloating() && shown(chat) && w.main->dockWidgetArea(chat) == Qt::RightDockWidgetArea);
		CHECK(chat->objectName() == QStringLiteral("certifried-chat"));
		activity->show(); // to see the tab group
		QApplication::processEvents();
		CHECK(tabbedWith(w.main.get(), chat, activity));
		activity->close();
		second = w.main->saveState();
	}

	// The third start: OBS's own restore puts them there (the places are theirs now).
	{
		Window w;
		QDockWidget *chat = w.module("chat", kChat);
		QDockWidget *activity = w.module("activity", kActivity);
		QDockWidget *controls = w.module("controls", kControls);
		CHECK(w.main->restoreState(second));
		w.main->show();
		QApplication::processEvents();
		CHECK(!chat->isFloating() && shown(chat) && w.main->dockWidgetArea(chat) == Qt::RightDockWidgetArea);
		CHECK(!shown(activity));
		CHECK(controls->isFloating() && shown(controls) && controls->geometry() == customFloating);
	}

	// No saved place under any name: the dock stays exactly where it was.
	{
		Window w;
		QDockWidget *chat = w.module("chat", kChat);
		w.main->show();
		QApplication::processEvents();
		CHECK(cf::inheritDockPlace(w.main.get(), chat, {"Something else_extraBrowser"}, {}) ==
		      cf::InheritResult::NoPlace);
		CHECK(chat->isFloating() && !shown(chat));
		CHECK(chat->objectName() == QStringLiteral("certifried-chat"));
		CHECK(cf::inheritDockPlace(w.main.get(), chat, {}, {}) == cf::InheritResult::NoPlace);
		// shown and floating, or shown and docked: kept as it was
		QDockWidget *activity = w.module("activity", kActivity);
		activity->show();
		activity->setGeometry(QRect(50, 40, 300, 300));
		QDockWidget *controls = w.module("controls", kControls);
		controls->setFloating(false);
		controls->show();
		QApplication::processEvents();
		const QRect before = activity->geometry();
		CHECK(cf::inheritDockPlace(w.main.get(), activity, {"Nothing_extraBrowser"}, {}) ==
		      cf::InheritResult::NoPlace);
		CHECK(cf::inheritDockPlace(w.main.get(), controls, {"Nothing_extraBrowser"}, {}) ==
		      cf::InheritResult::NoPlace);
		QApplication::processEvents();
		CHECK(activity->isFloating() && shown(activity) && activity->geometry() == before);
		CHECK(!controls->isFloating() && shown(controls) &&
		      w.main->dockWidgetArea(controls) == Qt::RightDockWidgetArea);
		CHECK(activity->objectName() == QStringLiteral("certifried-activity"));
	}

	// The custom dock Studio took is still there (the first start, or it was not taken out yet): nothing changes.
	{
		Window w;
		QDockWidget *custom = w.custom(kChat);
		QDockWidget *chat = w.module("chat", kChat);
		w.main->show();
		QApplication::processEvents();
		cf::DockMemory memory;
		cf::rememberInherit(memory, "chat", kChat);
		CHECK(cf::inheritDockPlace(w.main.get(), chat, cf::inheritCandidates(memory, "chat", kChat),
					   cf::takenCustomDocks(memory, "chat")) ==
		      cf::InheritResult::CustomStillThere);
		CHECK(chat->isFloating() && !shown(chat));
		CHECK(shown(custom));
	}

	// The person's own custom dock with the server dock's title, which Studio did not take: never waited for, never
	// touched. The built-in dock takes the place of the dock Studio did take (an older title), or else has no place.
	{
		Window w;
		QDockWidget *mine = w.custom(kChat);
		QDockWidget *chat = w.module("chat", kChat);
		// a place holder for "CertiFried Activity_extraBrowser" (and others)
		CHECK(w.main->restoreState(firstStartLayout()));
		w.main->show();
		QApplication::processEvents();
		const QRect mineBefore = mine->geometry();
		cf::DockMemory nothingTaken;
		CHECK(cf::inheritDockPlace(w.main.get(), chat, cf::inheritCandidates(nothingTaken, "chat", kChat),
					   cf::takenCustomDocks(nothingTaken, "chat")) == cf::InheritResult::NoPlace);
		CHECK(chat->isFloating() && !shown(chat));
		CHECK(chat->objectName() == QStringLiteral("certifried-chat"));
		cf::DockMemory tookOther;
		cf::rememberInherit(tookOther, "chat", kActivity); // Studio took a chat dock titled like this one
		CHECK(cf::inheritDockPlace(w.main.get(), chat, cf::inheritCandidates(tookOther, "chat", kChat),
					   cf::takenCustomDocks(tookOther, "chat")) == cf::InheritResult::Inherited);
		QApplication::processEvents();
		CHECK(!chat->isFloating() && w.main->dockWidgetArea(chat) == Qt::RightDockWidgetArea && !shown(chat));
		CHECK(chat->objectName() == QStringLiteral("certifried-chat"));
		CHECK(mine->objectName() == QString::fromStdString(cf::customDockObjectName(kChat)));
		CHECK(shown(mine) && mine->geometry() == mineBefore);
	}

	// No imported docks at all (the first run): docked on the right, tabbed together, shown.
	{
		Window w;
		QDockWidget *chat = w.module("chat", kChat);
		QDockWidget *activity = w.module("activity", kActivity);
		w.main->show();
		QApplication::processEvents();
		cf::placeDockDefault(w.main.get(), chat, nullptr);
		cf::placeDockDefault(w.main.get(), activity, chat);
		QApplication::processEvents();
		CHECK(!chat->isFloating() && w.main->dockWidgetArea(chat) == Qt::RightDockWidgetArea);
		CHECK(!activity->isFloating() && w.main->dockWidgetArea(activity) == Qt::RightDockWidgetArea);
		CHECK(shown(chat) && shown(activity));
		CHECK(tabbedWith(w.main.get(), chat, activity));
	}

	return CHECK_RESULT();
}
