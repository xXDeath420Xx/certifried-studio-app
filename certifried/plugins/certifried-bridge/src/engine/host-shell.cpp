#include "engine/host-shell.hpp"

#include "engine/host-link.hpp"
#include "engine/shell-rules.hpp"

#include <obs-module.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <objbase.h>
#include <shellapi.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cf {

using nlohmann::json;

namespace {

constexpr std::size_t kMaxArgs = 256;
constexpr std::size_t kMaxCommandLine = 32000; // CreateProcessW's limit is 32767 characters
constexpr std::size_t kMaxScriptLine = 8191;   // cmd.exe's own command-line limit
constexpr std::size_t kMaxQueued = 64;         // calls waiting for the worker (one stuck in Windows holds the rest)

// Strict UTF-8 to UTF-16: invalid input is refused, not replaced.
bool toWide(const std::string &in, std::wstring &out)
{
	out.clear();
	if (in.empty()) {
		return true;
	}
	if (in.size() > 64 * 1024) {
		return false;
	}
	const int n =
		MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in.data(), static_cast<int>(in.size()), nullptr, 0);
	if (n <= 0) {
		return false;
	}
	out.resize(static_cast<std::size_t>(n));
	return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in.data(), static_cast<int>(in.size()), out.data(),
				   n) == n;
}

// %ComSpec% as set for the app, or "" (shell.launch refuses it as the program, as it does cmd.exe).
std::wstring comSpec()
{
	wchar_t buf[MAX_PATH * 2];
	const DWORD n = GetEnvironmentVariableW(L"ComSpec", buf, static_cast<DWORD>(std::size(buf)));
	return n > 0 && n < std::size(buf) ? std::wstring(buf, n) : std::wstring();
}

// A string field that may be missing or null (""), else must be a string: false for any other type.
bool optionalString(const json &params, const char *key, std::wstring &out)
{
	out.clear();
	const auto it = params.find(key);
	if (it == params.end() || it->is_null()) {
		return true;
	}
	return it->is_string() && toWide(it->get<std::string>(), out);
}

// "args": missing or null (none), else an array of at most kMaxArgs strings: false for anything else.
bool optionalArgs(const json &params, std::vector<std::wstring> &out)
{
	out.clear();
	const auto a = params.find("args");
	if (a == params.end() || a->is_null()) {
		return true;
	}
	if (!a->is_array() || a->size() > kMaxArgs) {
		return false;
	}
	for (const json &item : *a) {
		std::wstring w;
		if (!item.is_string() || !toWide(item.get<std::string>(), w)) {
			return false;
		}
		out.push_back(std::move(w));
	}
	return true;
}

// Windows' own cmd.exe (<System32>\cmd.exe), never %ComSpec% or one found on PATH; "" when Windows will not say.
std::wstring systemCmd()
{
	wchar_t buf[MAX_PATH];
	const UINT n = GetSystemDirectoryW(buf, static_cast<UINT>(std::size(buf)));
	return n > 0 && n < std::size(buf) ? std::wstring(buf, n) + L"\\cmd.exe" : std::wstring();
}

// Starts `cmd` (lpApplicationName `app`) outside studio-engine's job and answers {pid} or 'failed'. Runs on the worker.
void startProcess(const std::wstring &app, const std::wstring &cmd, const std::wstring &cwd, bool hidden, DWORD flags,
		  const Reply &reply)
{
	std::vector<wchar_t> buf(cmd.begin(), cmd.end());
	buf.push_back(L'\0');
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	if (hidden) {
		si.dwFlags = STARTF_USESHOWWINDOW;
		si.wShowWindow = SW_HIDE;
	}
	PROCESS_INFORMATION pi{};
	const BOOL ok = CreateProcessW(app.c_str(), buf.data(), nullptr, nullptr, FALSE,
				       flags | CREATE_NEW_PROCESS_GROUP | CREATE_UNICODE_ENVIRONMENT |
					       CREATE_DEFAULT_ERROR_MODE,
				       nullptr, cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
	if (!ok) {
		const DWORD e = GetLastError();
		reply.fail("failed", "Windows could not start it (error " + std::to_string(e) + ")");
		return;
	}
	const DWORD pid = pi.dwProcessId;
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	reply.ok(json{{"pid", pid}});
}

} // namespace

class ShellWorker {
public:
	struct State {
		std::mutex mutex;
		std::condition_variable cv;
		std::deque<std::function<void()>> queue;
		bool stopping = false;
		std::atomic<bool> done{false};
	};

	ShellWorker()
	{
		// The thread owns the state, so it may outlive this object (a call stuck in Windows at exit). Leaving it
		// detached is safe because the code it runs stays loaded: libobs never unloads a plugin's DLL
		// (libobs/obs-module.c:873, free_module: "os_dlclose(mod->module);" is commented out), and at process exit
		// Windows ends the thread.
		auto s = state_;
		thread_ = std::thread([s] {
			const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
			for (;;) {
				std::function<void()> job;
				{
					std::unique_lock<std::mutex> lock(s->mutex);
					s->cv.wait(lock, [&s] { return s->stopping || !s->queue.empty(); });
					if (s->queue.empty()) {
						break;
					}
					job = std::move(s->queue.front());
					s->queue.pop_front();
				}
				try {
					job();
				} catch (...) {
					blog(LOG_WARNING, "[certifried-bridge] a shell call failed");
				}
			}
			if (SUCCEEDED(com)) {
				CoUninitialize();
			}
			s->done = true;
		});
	}

	enum class Posted { Queued, Stopping, Full };

	Posted post(std::function<void()> job)
	{
		std::lock_guard<std::mutex> lock(state_->mutex);
		if (state_->stopping) {
			return Posted::Stopping;
		}
		if (state_->queue.size() >= kMaxQueued) {
			return Posted::Full;
		}
		state_->queue.push_back(std::move(job));
		state_->cv.notify_one();
		return Posted::Queued;
	}

	void stop()
	{
		std::deque<std::function<void()>> dropped;
		{
			std::lock_guard<std::mutex> lock(state_->mutex);
			if (state_->stopping) {
				return;
			}
			state_->stopping = true;
			dropped.swap(state_->queue);
			state_->cv.notify_one();
		}
		// Destroyed after unlocking: each pending job's Reply answers 'no_reply' as it goes, which writes to the
		// engine and must not run under the worker's lock.
		dropped.clear();
		const ULONGLONG until = GetTickCount64() + 1000;
		while (!state_->done && GetTickCount64() < until) {
			Sleep(10);
		}
		if (state_->done) {
			thread_.join();
		} else {
			thread_.detach();
		}
	}

	~ShellWorker() { stop(); }

private:
	std::shared_ptr<State> state_ = std::make_shared<State>();
	std::thread thread_;
};

std::shared_ptr<ShellWorker> addShellMethods(HostMethods &methods)
{
	auto worker = std::make_shared<ShellWorker>();
	std::weak_ptr<ShellWorker> weak = worker;
	auto post = [weak](std::function<void()> job) {
		auto w = weak.lock();
		return w ? w->post(std::move(job)) : ShellWorker::Posted::Stopping;
	};
	// A call the worker did not take is answered at once: the app is closing, or too many calls are waiting.
	const auto refuse = [](ShellWorker::Posted why, const Reply &reply) {
		if (why == ShellWorker::Posted::Full) {
			reply.fail("busy", "the app is still busy opening other things; try again in a moment");
		} else {
			reply.fail("host_stopping", "the app is closing");
		}
	};

	methods.add("shell.open", [post, refuse](const json &params, Reply reply) {
		// A target Studio may not open is answered as Studio answers invalid parameters ('bad_params'); a target
		// Windows could not open is a result text, as Electron's openPath.
		const auto t = params.find("target"); // end() when params is not an object
		std::wstring target;
		if (t == params.end() || !t->is_string() || !toWide(t->get<std::string>(), target)) {
			reply.fail("bad_params", "shell.open needs {target: a string}");
			return;
		}
		const std::string refused = checkOpenTarget(target);
		if (!refused.empty()) {
			reply.fail("bad_params", refused);
			return;
		}
		const ShellWorker::Posted queued = post([target, reply] {
			SHELLEXECUTEINFOW sei{};
			sei.cbSize = sizeof(sei);
			sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
			sei.lpVerb = L"open";
			sei.lpFile = target.c_str();
			sei.nShow = SW_SHOWNORMAL;
			const BOOL ok = ShellExecuteExW(&sei);
			const DWORD lastError = ok ? 0 : GetLastError();
			reply.ok(ok ? std::string()
				    : shellOpenError(static_cast<long long>(reinterpret_cast<INT_PTR>(sei.hInstApp)),
						     lastError));
		});
		if (queued != ShellWorker::Posted::Queued) {
			refuse(queued, reply);
		}
	});

	methods.add("shell.launch", [post, refuse](const json &params, Reply reply) {
		std::wstring file, cwd;
		std::vector<std::wstring> args;
		bool hidden = false;
		bool shapeOk = params.is_object();
		if (shapeOk) {
			const auto f = params.find("file");
			shapeOk = f != params.end() && f->is_string() && toWide(f->get<std::string>(), file) &&
				  optionalString(params, "cwd", cwd) && optionalArgs(params, args);
		}
		if (shapeOk) {
			const auto h = params.find("hidden");
			if (h != params.end() && !h->is_null()) {
				shapeOk = shapeOk && h->is_boolean();
				hidden = h->is_boolean() && h->get<bool>();
			}
		}
		if (!shapeOk) {
			reply.fail(
				"bad_params",
				"shell.launch needs {file: string, args?: [strings], cwd?: string, hidden?: boolean}");
			return;
		}
		const std::string refused = checkLaunch(file, args, cwd, comSpec());
		if (!refused.empty()) {
			reply.fail("protected", refused);
			return;
		}
		std::wstring cmd = commandLine(file, args);
		if (cmd.size() > kMaxCommandLine) {
			reply.fail("bad_params", "the program's arguments are too long");
			return;
		}
		// As Node's spawn({detached: true}): its own process group, no console shared with the app.
		const ShellWorker::Posted queued = post([file, cwd, cmd, hidden, reply] {
			startProcess(file, cmd, cwd, hidden, DETACHED_PROCESS, reply);
		});
		if (queued != ShellWorker::Posted::Queued) {
			refuse(queued, reply);
		}
	});

	methods.add("shell.runScript", [post, refuse](const json &params, Reply reply) {
		std::wstring file, cwd;
		std::vector<std::wstring> args;
		bool shapeOk = params.is_object();
		if (shapeOk) {
			const auto f = params.find("file");
			shapeOk = f != params.end() && f->is_string() && toWide(f->get<std::string>(), file) &&
				  optionalString(params, "cwd", cwd) && optionalArgs(params, args);
		}
		if (!shapeOk) {
			reply.fail("bad_params",
				   "shell.runScript needs {file: string, args?: [strings], cwd?: string}");
			return;
		}
		const std::string refused = checkRunScript(file, args, cwd);
		if (!refused.empty()) {
			reply.fail("protected", refused);
			return;
		}
		const std::wstring cmdExe = systemCmd();
		if (cmdExe.empty()) {
			reply.fail("failed", "Windows did not say where its cmd.exe is");
			return;
		}
		std::wstring cmd = scriptCommandLine(cmdExe, file, args);
		if (cmd.size() > kMaxScriptLine) {
			reply.fail("bad_params", "the batch file's arguments are too long");
			return;
		}
		// Hidden, as Studio ran scripts (windowsHide): cmd gets a console without a window, which the console programs
		// the script starts share (DETACHED_PROCESS would give each of them a new, visible console).
		const ShellWorker::Posted queued = post(
			[cmdExe, cwd, cmd, reply] { startProcess(cmdExe, cmd, cwd, true, CREATE_NO_WINDOW, reply); });
		if (queued != ShellWorker::Posted::Queued) {
			refuse(queued, reply);
		}
	});
	return worker;
}

bool postToShellWorker(const std::weak_ptr<ShellWorker> &worker, std::function<void()> job)
{
	auto w = worker.lock();
	return w && w->post(std::move(job)) == ShellWorker::Posted::Queued;
}

void stopShellWorker(const std::shared_ptr<ShellWorker> &worker)
{
	if (worker) {
		worker->stop();
	}
}

} // namespace cf
