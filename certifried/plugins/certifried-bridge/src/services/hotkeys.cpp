#include "services/hotkeys.hpp"

#include "services/service-rules.hpp"

#include <obs-module.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace cf {

using nlohmann::json;

namespace {

constexpr UINT kRunJobs = WM_APP + 1;
constexpr UINT kStop = WM_APP + 2;
constexpr std::size_t kMaxHotkeys = 256;
constexpr int kMaxAtom = 0xBFFF; // RegisterHotKey's range for an application
constexpr wchar_t kWindowClass[] = L"CertiFriedBridgeHotkeys";

} // namespace

struct GlobalHotkeys::State {
	Pressed pressed;

	std::mutex mutex;
	std::condition_variable cv;
	std::deque<std::function<void()>> jobs;
	bool started = false; // the thread has made its window (or failed to)
	bool stopping = false;
	std::atomic<HWND> hwnd{nullptr};
	std::atomic<bool> done{false};
	std::thread thread;

	// The hotkey thread's own (no lock).
	std::map<std::string, int> byId;
	std::map<int, std::string> byAtom;
	int nextAtom = 1;

	bool post(std::function<void()> job)
	{
		std::lock_guard<std::mutex> lock(mutex);
		const HWND h = hwnd.load();
		if (stopping || !h) {
			return false;
		}
		jobs.push_back(std::move(job));
		if (!PostMessageW(h, kRunJobs, 0, 0)) {
			jobs.pop_back();
			return false;
		}
		return true;
	}

	void runJobs()
	{
		for (;;) {
			std::function<void()> job;
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (jobs.empty()) {
					return;
				}
				job = std::move(jobs.front());
				jobs.pop_front();
			}
			try {
				job();
			} catch (...) {
				blog(LOG_WARNING, "[certifried-bridge] a hotkey request failed");
			}
		}
	}

	void dropAll()
	{
		const HWND h = hwnd.load();
		for (const auto &entry : byAtom) {
			UnregisterHotKey(h, entry.first);
		}
		byAtom.clear();
		byId.clear();
	}

	void drop(const std::string &id)
	{
		const auto it = byId.find(id);
		if (it == byId.end()) {
			return;
		}
		UnregisterHotKey(hwnd.load(), it->second);
		byAtom.erase(it->second);
		byId.erase(it);
	}

	int freeAtom()
	{
		for (int tries = 0; tries < kMaxAtom; ++tries) {
			const int atom = nextAtom;
			nextAtom = nextAtom >= kMaxAtom ? 1 : nextAtom + 1;
			if (!byAtom.count(atom)) {
				return atom;
			}
		}
		return 0;
	}
};

namespace {

LRESULT CALLBACK hotkeyWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	auto *state = reinterpret_cast<GlobalHotkeys::State *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
	if (state) {
		try {
			switch (msg) {
			case kRunJobs:
				state->runJobs();
				return 0;
			case WM_HOTKEY: {
				const auto it = state->byAtom.find(static_cast<int>(wParam));
				if (it != state->byAtom.end() && state->pressed) {
					state->pressed(it->second);
				}
				return 0;
			}
			case kStop:
				state->dropAll();
				DestroyWindow(hwnd);
				return 0;
			case WM_DESTROY:
				PostQuitMessage(0);
				return 0;
			default:
				break;
			}
		} catch (...) {
			blog(LOG_WARNING, "[certifried-bridge] the hotkey window hit an error");
			return 0;
		}
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void threadMain(std::shared_ptr<GlobalHotkeys::State> s)
{
	HWND hwnd = nullptr;
	try {
		WNDCLASSEXW wc{};
		wc.cbSize = sizeof(wc);
		wc.lpfnWndProc = hotkeyWndProc;
		wc.hInstance = GetModuleHandleW(nullptr);
		wc.lpszClassName = kWindowClass;
		RegisterClassExW(&wc); // a second GlobalHotkeys reuses the class (ERROR_CLASS_ALREADY_EXISTS)
		hwnd = CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance,
				       nullptr);
		if (hwnd) {
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(s.get()));
		}
	} catch (...) {
		hwnd = nullptr;
	}
	{
		std::lock_guard<std::mutex> lock(s->mutex);
		s->hwnd = hwnd;
		s->started = true;
	}
	s->cv.notify_all();
	if (!hwnd) {
		blog(LOG_WARNING, "[certifried-bridge] global hotkeys are off: their window could not be made");
		s->done = true;
		return;
	}
	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
		DispatchMessageW(&msg);
	}
	s->hwnd = nullptr;
	s->done = true;
}

} // namespace

GlobalHotkeys::GlobalHotkeys(Pressed pressed) : state_(std::make_shared<State>())
{
	state_->pressed = std::move(pressed);
	state_->thread = std::thread(threadMain, state_);
	std::unique_lock<std::mutex> lock(state_->mutex);
	state_->cv.wait_for(lock, std::chrono::seconds(2), [this] { return state_->started; });
}

GlobalHotkeys::~GlobalHotkeys()
{
	stop();
}

void GlobalHotkeys::registerKey(const std::string &id, unsigned mods, unsigned vk, Reply reply)
{
	std::weak_ptr<State> weak = state_;
	const bool queued = state_->post([weak, id, mods, vk, reply] {
		auto s = weak.lock();
		if (!s) {
			return;
		}
		s->drop(id); // the same id again: its new accelerator replaces the old one
		if (s->byId.size() >= kMaxHotkeys) {
			reply.fail("too_many", "too many global shortcuts");
			return;
		}
		const int atom = s->freeAtom();
		if (!atom || !RegisterHotKey(s->hwnd.load(), atom, mods | MOD_NOREPEAT, vk)) {
			const DWORD err = atom ? GetLastError() : 0;
			if (err == ERROR_HOTKEY_ALREADY_REGISTERED) {
				reply.fail("in_use", "another program already uses this shortcut");
			} else {
				reply.fail("failed",
					   "Windows refused the shortcut (error " + std::to_string(err) + ")");
			}
			return;
		}
		s->byId[id] = atom;
		s->byAtom[atom] = id;
		reply.ok(json::object());
	});
	if (!queued) {
		reply.fail("failed", "global shortcuts are not available");
	}
}

void GlobalHotkeys::unregisterKey(const std::string &id, Reply reply)
{
	std::weak_ptr<State> weak = state_;
	const bool queued = state_->post([weak, id, reply] {
		if (auto s = weak.lock()) {
			s->drop(id); // an id it does not hold: nothing to do
		}
		reply.ok(json::object());
	});
	if (!queued) {
		reply.ok(json::object()); // nothing is registered without the thread
	}
}

void GlobalHotkeys::unregisterAll()
{
	std::weak_ptr<State> weak = state_;
	state_->post([weak] {
		if (auto s = weak.lock()) {
			s->dropAll();
		}
	});
}

void GlobalHotkeys::stop()
{
	std::deque<std::function<void()>> dropped;
	HWND h = nullptr;
	{
		std::lock_guard<std::mutex> lock(state_->mutex);
		if (state_->stopping) {
			return;
		}
		state_->stopping = true;
		dropped.swap(state_->jobs);
		h = state_->hwnd.load();
	}
	dropped.clear(); // their Replies answer 'no_reply', outside the lock
	if (h) {
		PostMessageW(h, kStop, 0, 0);
	}
	// The thread only unregisters and closes its window; it owns its state, so it may be left if Windows stalls.
	const ULONGLONG until = GetTickCount64() + 1000;
	while (!state_->done && GetTickCount64() < until) {
		Sleep(5);
	}
	if (state_->thread.joinable()) {
		if (state_->done) {
			state_->thread.join();
		} else {
			state_->thread.detach();
		}
	}
}

void addHotkeyMethods(HostMethods &methods, GlobalHotkeys &hotkeys)
{
	GlobalHotkeys *h = &hotkeys;
	methods.add("hotkey.register", [h](const json &params, Reply reply) {
		std::string id;
		ParsedAccelerator accelerator;
		const std::string why = parseHotkeyRegister(params, id, accelerator);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		h->registerKey(id, accelerator.mods, accelerator.vk, reply);
	});
	methods.add("hotkey.unregister", [h](const json &params, Reply reply) {
		std::string id;
		const std::string why = parseHotkeyId(params, id);
		if (!why.empty()) {
			reply.fail("bad_params", why);
			return;
		}
		h->unregisterKey(id, reply);
	});
}

} // namespace cf
