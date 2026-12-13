#pragma once

// Closing while browser docks load (Task 4.4a). Root cause of the crash at the first-run wizard's restart (Task 4.4, the
// owner's PC; both process dumps): CEF's thread ran obs-browser's QCefWidgetInternal::Init task
// (CefBrowserHost::CreateBrowserSync) for a browser dock widget that the close had already deleted; CEF's check failed
// (80000003 on CrBrowserMain), and the second fault (Qt6Core c0000005) was the same widget's OnBeforeClose signal sent
// to freed memory. obs-browser queues that task with a raw pointer to the widget the first time the widget shows, and
// the widget's destructor closes only a browser that exists already (dock-rules.hpp settleRoundDone). A dock that
// starts loading shortly before the close, while CEF's thread is busy making other browsers, hits it: the Studio dock
// opened its page 0.3 s after the wizard asked for the restart.
//
// The fix: before browser widgets go, a barrier task is queued on CEF's thread behind obs-browser's tasks, and the close
// waits until it ran (in rounds, until no widget queued its task after the barrier). The barrier goes through libcef's
// C API (cef_post_task on TID_UI), the queue obs-browser's QueueCEFTask uses; tasks there run in the order they were
// queued. Qt thread only.

#include <QObject>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>

namespace cf {

// The obs-browser widgets of the app (QApplication::allWidgets(), class QCefWidget) that have queued the task making
// their browser: obs-browser gives such a widget its window container (its only QWidget child) when it queues it.
std::set<std::uintptr_t> queuedBrowserWidgets();

// obs-browser has started CEF (QCef::initialized). libcef is loaded at every start, but CEF only runs once a browser was
// wanted, and libcef's C API must not be called before.
bool cefRunning();

// Queues a barrier task on CEF's thread. The flag is set on CEF's thread when it ran. Null when CEF is not running
// (cefRunning; then obs-browser cannot queue anything either) or libcef's task API is missing. busyMs > 0 (the CI test
// only, CF_SMOKE_WIZARD): the task first keeps CEF's thread busy that long, as making several browsers at once does.
std::shared_ptr<std::atomic<bool>> postCefBarrier(std::uint32_t busyMs = 0);

enum class SettleResult {
	Settled,   // every queued task ran before the barrier of the last round
	NoBrowser, // CEF is not running: nothing is queued
	TimedOut,  // CEF's thread did not run the barrier in time, or the rounds did not settle
};
const char *settleResultName(SettleResult r);

// Blocks with Qt's events running (CEF's thread makes a browser's window as a child of a Qt window, so it may wait for
// this thread; user input is held back) until the browser widgets settled or `timeout` passed. `rounds` gets the
// barrier rounds run, `widgets` the browser widgets that had queued their making when it ended.
SettleResult settleBrowsersNow(std::chrono::milliseconds timeout, int *rounds = nullptr, int *widgets = nullptr);

// The same without blocking: `then(result, rounds)` runs later on the Qt thread. Deleting `context` cancels it (then is
// never called).
void settleBrowsersThen(QObject *context, std::chrono::milliseconds timeout,
			std::function<void(SettleResult result, int rounds)> then);

} // namespace cf
