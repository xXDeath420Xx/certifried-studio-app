#include "docks/dock-place.hpp"

#include <QDockWidget>
#include <QMainWindow>
#include <QRect>
#include <QString>

namespace cf {

InheritResult inheritDockPlace(QMainWindow *main, QDockWidget *dock, const std::vector<std::string> &candidates)
{
	if (!main || !dock || candidates.empty()) {
		return InheritResult::NoPlace;
	}
	for (const std::string &name : candidates) {
		QDockWidget *live = main->findChild<QDockWidget *>(QString::fromStdString(name));
		if (live && live != dock) {
			return InheritResult::CustomStillThere;
		}
	}
	// restoreDockWidget fills a place holder of the dock's object name, and only for a dock that is not in the layout.
	// Taking the dock out leaves a place holder of its own under its current name (QDockAreaLayoutInfo::takeAt), so it
	// is parked under a name nothing else uses first: never a second place holder named like the dock or a candidate.
	// It is docked before it is taken out: restoreDockWidget makes only a floating place floating, and unfloating a dock
	// that is out of the layout would itself restore it (QDockWidgetPrivate::setWindowState) under the wrong name.
	const QString own = dock->objectName();
	const QString parked = own + QStringLiteral("-before-inherit");
	const bool wasFloating = dock->isFloating();
	const bool wasHidden = dock->isHidden();
	const QRect floatingGeometry = dock->geometry();
	dock->setFloating(false);
	dock->setObjectName(parked);
	main->removeDockWidget(dock);
	bool inherited = false;
	for (const std::string &name : candidates) {
		dock->setObjectName(QString::fromStdString(name));
		if (main->restoreDockWidget(dock)) {
			inherited = true;
			break;
		}
	}
	if (!inherited) {
		// back to its own place (the parked place holder is used up), floating and shown or hidden as it was
		dock->setObjectName(parked);
		if (!main->restoreDockWidget(dock)) {
			main->addDockWidget(Qt::RightDockWidgetArea, dock); // never expected
		}
		if (wasFloating) {
			dock->setFloating(true);
			dock->setGeometry(floatingGeometry);
		}
		dock->setVisible(!wasHidden);
	}
	// What remains of the parked name after an inherit is one hidden place holder in the saved layout, never used again.
	dock->setObjectName(own);
	return inherited ? InheritResult::Inherited : InheritResult::NoPlace;
}

void placeDockDefault(QMainWindow *main, QDockWidget *dock, QDockWidget *tabWith)
{
	if (!main || !dock) {
		return;
	}
	if (tabWith && tabWith != dock && !tabWith->isFloating() &&
	    main->dockWidgetArea(tabWith) != Qt::NoDockWidgetArea) {
		dock->setFloating(false);
		main->tabifyDockWidget(tabWith, dock);
	} else {
		dock->setFloating(false);
		main->addDockWidget(Qt::RightDockWidgetArea, dock);
	}
	dock->show();
}

} // namespace cf
