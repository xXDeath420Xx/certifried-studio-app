#include "docks/browser-settle.hpp"

#include "docks/dock-rules.hpp"

#include <browser-panel.hpp>
#include <obs-module.h>

#include <QApplication>
#include <QEventLoop>
#include <QTimer>
#include <QWidget>

#include <windows.h>

#include <type_traits>
#include <utility>

namespace cf {

namespace {

// libcef's C API (include/capi/cef_base_capi.h and cef_task_capi.h; the same layout from CEF 3 to the CEF this app
// ships): a ref-counted task struct whose first member is the base. Ownership: the caller hands one reference to
// cef_post_task, and CEF releases it after the task ran or when it drops the task (also when posting fails).
struct CefBaseRefCounted {
	size_t size;
	void(__stdcall *add_ref)(CefBaseRefCounted *self);
	int(__stdcall *release)(CefBaseRefCounted *self);
	int(__stdcall *has_one_ref)(CefBaseRefCounted *self);
	int(__stdcall *has_at_least_one_ref)(CefBaseRefCounted *self);
};
struct CefTask {
	CefBaseRefCounted base;
	void(__stdcall *execute)(CefTask *self);
};
using CefPostTaskFn = int(__cdecl *)(int threadId, CefTask *task);
constexpr int kTidUi = 0; // cef_thread_id_t TID_UI: the browser process's UI thread (obs-browser's QueueCEFTask)

struct BarrierState {
	std::shared_ptr<std::atomic<bool>> ran;
	std::uint32_t busyMs = 0;
};

// Standard layout with the C struct first, so CEF's pointer to `task` is a pointer to the whole.
struct BarrierTask {
	CefTask task;
	volatile LONG refs;
	BarrierState *state;
};
static_assert(std::is_standard_layout_v<BarrierTask>);

BarrierTask *fromBase(CefBaseRefCounted *self)
{
	return reinterpret_cast<BarrierTask *>(self);
}

void __stdcall addRef(CefBaseRefCounted *self)
{
	InterlockedIncrement(&fromBase(self)->refs);
}

int __stdcall release(CefBaseRefCounted *self)
{
	BarrierTask *t = fromBase(self);
	if (InterlockedDecrement(&t->refs) == 0) {
		delete t->state;
		delete t;
		return 1;
	}
	return 0;
}

int __stdcall hasOneRef(CefBaseRefCounted *self)
{
	return InterlockedCompareExchange(&fromBase(self)->refs, 0, 0) == 1;
}

int __stdcall hasAtLeastOneRef(CefBaseRefCounted *self)
{
	return InterlockedCompareExchange(&fromBase(self)->refs, 0, 0) >= 1;
}

void __stdcall execute(CefTask *self)
{
	// CEF's thread: nothing here may throw or touch Qt.
	BarrierState *s = reinterpret_cast<BarrierTask *>(self)->state;
	if (s->busyMs > 0) {
		Sleep(s->busyMs);
	}
	s->ran->store(true, std::memory_order_release);
}

// CEF may release a task it never ran while it shuts down, in obs-browser's unload, which can come after this module's.
// So once a task was handed to CEF this module stays loaded until the process ends (as the performance guard's does).
void pinModule()
{
	static std::atomic<bool> pinned{false};
	if (pinned.exchange(true)) {
		return;
	}
	HMODULE self = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
				reinterpret_cast<LPCWSTR>(&pinModule), &self)) {
		blog(LOG_WARNING, "[certifried-bridge] browser docks: this module could not be kept loaded (error %lu)",
		     GetLastError());
	}
}

// Queued slot calls run now (obs-browser queues the task making a browser from a zero-time single shot, which Qt 6
// posts as a meta-call event), so every widget that is going to queue its task has done so.
void runQueuedCalls()
{
	QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
}

class Settler : public QObject {
public:
	Settler(QObject *parent, std::chrono::milliseconds timeout, std::function<void(SettleResult, int)> done)
		: QObject(parent),
		  deadline_(std::chrono::steady_clock::now() + timeout),
		  done_(std::move(done))
	{
		poll_ = new QTimer(this);
		poll_->setInterval(10);
		connect(poll_, &QTimer::timeout, this, [this]() {
			try {
				poll();
			} catch (...) {
				finish(SettleResult::TimedOut);
			}
		});
	}

	int widgets() const { return widgets_; }

	// Deleted (later, never inside its own poll) once it finished.
	void deleteWhenDone() { deleteWhenDone_ = true; }

	void start()
	{
		try {
			round();
		} catch (...) {
			finish(SettleResult::TimedOut);
		}
	}

private:
	void round()
	{
		runQueuedCalls();
		before_ = queuedBrowserWidgets();
		widgets_ = static_cast<int>(before_.size());
		ran_ = postCefBarrier();
		if (!ran_) {
			finish(SettleResult::NoBrowser);
			return;
		}
		++rounds_;
		poll_->start();
	}

	void poll()
	{
		if (finished_) {
			return;
		}
		if (!ran_->load(std::memory_order_acquire)) {
			if (std::chrono::steady_clock::now() >= deadline_) {
				finish(SettleResult::TimedOut);
			}
			return;
		}
		poll_->stop();
		runQueuedCalls();
		const std::set<std::uintptr_t> after = queuedBrowserWidgets();
		widgets_ = static_cast<int>(after.size());
		if (settleRoundDone(before_, after)) {
			finish(SettleResult::Settled);
		} else if (rounds_ >= kMaxSettleRounds || std::chrono::steady_clock::now() >= deadline_) {
			finish(SettleResult::TimedOut);
		} else {
			round();
		}
	}

	void finish(SettleResult r)
	{
		if (finished_) {
			return;
		}
		finished_ = true;
		poll_->stop();
		if (done_) {
			auto done = std::move(done_);
			done(r, rounds_);
		}
		if (deleteWhenDone_) {
			deleteLater();
		}
	}

	std::chrono::steady_clock::time_point deadline_;
	std::function<void(SettleResult, int)> done_;
	QTimer *poll_ = nullptr;
	std::set<std::uintptr_t> before_;
	std::shared_ptr<std::atomic<bool>> ran_;
	int rounds_ = 0;
	int widgets_ = 0;
	bool finished_ = false;
	bool deleteWhenDone_ = false;
};

} // namespace

std::set<std::uintptr_t> queuedBrowserWidgets()
{
	std::set<std::uintptr_t> out;
	for (QWidget *w : QApplication::allWidgets()) {
		if (w && w->inherits("QCefWidget") && w->findChild<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) {
			out.insert(reinterpret_cast<std::uintptr_t>(w));
		}
	}
	return out;
}

bool cefRunning()
{
	// libcef is loaded with obs-browser at every start, but CEF itself only once a browser is wanted; cef_post_task
	// without a running CEF fails CEF's own check and ends the app (found in the local test of this fix). obs-browser
	// says whether CefInitialize has finished (QCef::initialized, its cef_started_event).
	std::unique_ptr<QCef> qcef(obs_browser_init_panel());
	return qcef && qcef->initialized();
}

std::shared_ptr<std::atomic<bool>> postCefBarrier(std::uint32_t busyMs)
{
	if (!cefRunning()) {
		return nullptr;
	}
	HMODULE cef = GetModuleHandleW(L"libcef.dll");
	if (!cef) {
		return nullptr;
	}
	auto post = reinterpret_cast<CefPostTaskFn>(GetProcAddress(cef, "cef_post_task"));
	if (!post) {
		return nullptr;
	}
	pinModule();
	auto ran = std::make_shared<std::atomic<bool>>(false);
	auto *t = new BarrierTask{};
	t->task.base.size = sizeof(CefTask);
	t->task.base.add_ref = addRef;
	t->task.base.release = release;
	t->task.base.has_one_ref = hasOneRef;
	t->task.base.has_at_least_one_ref = hasAtLeastOneRef;
	t->task.execute = execute;
	t->refs = 1; // handed to CEF
	t->state = new BarrierState{ran, busyMs};
	// From here CEF owns `t` (it releases it also when posting fails).
	if (!post(kTidUi, &t->task)) {
		return nullptr;
	}
	return ran;
}

const char *settleResultName(SettleResult r)
{
	switch (r) {
	case SettleResult::Settled:
		return "settled";
	case SettleResult::NoBrowser:
		return "no browser running";
	case SettleResult::TimedOut:
		return "timed out";
	}
	return "?";
}

SettleResult settleBrowsersNow(std::chrono::milliseconds timeout, int *rounds, int *widgets)
{
	SettleResult result = SettleResult::TimedOut;
	int n = 0;
	bool finished = false;
	QEventLoop loop;
	Settler settler(nullptr, timeout, [&](SettleResult r, int k) {
		result = r;
		n = k;
		finished = true;
		loop.quit();
	});
	settler.start();
	if (!finished) {
		// Ends at the latest at the deadline (the settler's poll); an outside exit() of every loop ends it earlier.
		loop.exec(QEventLoop::ExcludeUserInputEvents);
	}
	if (rounds) {
		*rounds = n;
	}
	if (widgets) {
		*widgets = settler.widgets();
	}
	return finished ? result : SettleResult::TimedOut;
}

void settleBrowsersThen(QObject *context, std::chrono::milliseconds timeout,
			std::function<void(SettleResult result, int rounds)> then)
{
	if (!context) {
		return;
	}
	auto *settler = new Settler(context, timeout, [then = std::move(then)](SettleResult r, int k) {
		try {
			if (then) {
				then(r, k);
			}
		} catch (...) {
			blog(LOG_WARNING, "[certifried-bridge] browser docks: the step after the barrier failed");
		}
	});
	settler->deleteWhenDone();
	QTimer::singleShot(0, settler, [settler]() { settler->start(); });
}

} // namespace cf
