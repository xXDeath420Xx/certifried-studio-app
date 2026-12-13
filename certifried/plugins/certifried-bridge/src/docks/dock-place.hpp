#pragma once

// Task 2.14: where the CertiFried server docks go in OBS's dock layout. Qt Widgets only (no libobs), so
// tests/dock-place-test.cpp runs it against a real QMainWindow and a saved layout.
//
// OBS saves the dock layout (user.ini DockState) with QMainWindow::saveState, keyed by each dock's object name. A custom
// browser dock is named <title>_extraBrowser (dock-rules customDockObjectName). When the bridge takes the CertiFried
// custom docks out of ExtraBrowserDocks (Task 2.7), restoreState keeps their saved places as Qt place holders, saved
// again at every exit. inheritDockPlace puts a server dock into such a place: in the same dock area or tab group, or
// floating at the same spot, shown or hidden as that dock was.

#include <string>
#include <vector>

class QDockWidget;
class QMainWindow;

namespace cf {

enum class InheritResult {
	CustomStillThere, // a dock Studio took (`taken`) still exists (not taken out yet): nothing was changed
	Inherited,        // the dock took the first saved place found
	NoPlace,          // no saved place under any name: the dock is back where it was
};

// `dock` is in `main`'s layout. Its object name is the same afterwards. Nothing is changed when `candidates` is empty.
// `taken`: the custom docks Studio took for this dock (dock-rules takenCustomDocks); only these are waited for. A candidate
// name that belongs to a dock that still exists but was not taken (the person's own dock with that title) is skipped.
InheritResult inheritDockPlace(QMainWindow *main, QDockWidget *dock, const std::vector<std::string> &candidates,
			       const std::vector<std::string> &taken);

// A server dock with no saved place (the first time it exists): docked on the right, in a tab next to `tabWith` when
// that one is docked, and shown.
void placeDockDefault(QMainWindow *main, QDockWidget *dock, QDockWidget *tabWith);

} // namespace cf
