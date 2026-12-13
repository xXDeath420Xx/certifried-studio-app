#include "engine/supervisor.hpp"

#include "engine/engine-config.hpp"
#include "engine/frame.hpp"
#include "engine/shell-rules.hpp"

#include <obs-module.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <bcrypt.h>
#include <knownfolders.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cwctype>
#include <deque>
#include <fstream>
#include <iterator>
#include <vector>

namespace cf {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

constexpr const char *kStartingText = "Studio is starting…";
constexpr const char *kImportingText = "Studio is importing your settings…";
constexpr const char *kRestartingText = "Studio is restarting…";
constexpr const char *kStoppedText = "Studio has stopped.";

constexpr std::size_t kWriteQueueLimit = 8u * 1024 * 1024; // bytes waiting for the engine's stdin
constexpr DWORD kPipeBuffer = 64 * 1024;
constexpr DWORD kDrainMs = 500;                                 // after an exit: let the readers reach the end
constexpr std::size_t kEngineLogMessageMax = 2000;              // engine.log text in the OBS log
constexpr std::uintmax_t kEngineLogFileMax = 10u * 1024 * 1024; // per day
constexpr std::size_t kEngineLogFilesKept = 10;

fs::path nodeExe(const fs::path &engineDir)
{
	return engineDir / L"node.exe";
}

fs::path engineMain(const fs::path &engineDir)
{
	return engineDir / L"app" / L"src" / L"engine" / L"engine-main.js";
}

// fs::path to UTF-8 without throwing (a path with a lone UTF-16 surrogate cannot be converted): "" then.
std::string safeU8(const fs::path &p)
{
	try {
		return p.u8string();
	} catch (...) {
		return std::string();
	}
}

std::uint64_t creationTime(HANDLE process)
{
	FILETIME created{}, exited{}, kernel{}, user{};
	if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) {
		return 0;
	}
	return (static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

void closeHandle(HANDLE &h)
{
	if (h && h != INVALID_HANDLE_VALUE) {
		CloseHandle(h);
	}
	h = nullptr;
}

std::string newToken()
{
	unsigned char bytes[32];
	if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
		return std::string();
	}
	std::string token = toHex(bytes, sizeof(bytes));
	SecureZeroMemory(bytes, sizeof(bytes));
	return token;
}

std::string readSmallFile(const fs::path &path)
{
	std::ifstream in(path, std::ios::binary);
	if (!in) {
		return std::string();
	}
	std::string text;
	char buf[4096];
	while (in.read(buf, sizeof(buf)) || in.gcount() > 0) {
		text.append(buf, static_cast<std::size_t>(in.gcount()));
		if (text.size() > 1024 * 1024) {
			return std::string();
		}
	}
	return text;
}

// The app's environment without variables that would load code into node or change its module lookup.
std::vector<wchar_t> engineEnvironment()
{
	std::vector<wchar_t> block;
	wchar_t *env = GetEnvironmentStringsW();
	if (!env) {
		return block;
	}
	for (const wchar_t *p = env; *p; p += wcslen(p) + 1) {
		std::wstring entry(p);
		std::wstring name = entry.substr(0, entry.find(L'=', 1));
		std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return std::towupper(c); });
		if (name == L"NODE_OPTIONS" || name == L"NODE_PATH") {
			continue;
		}
		block.insert(block.end(), entry.begin(), entry.end());
		block.push_back(L'\0');
	}
	FreeEnvironmentStringsW(env);
	block.push_back(L'\0');
	return block;
}

// Waits up to `ms` for a thread to say it is done.
void waitDone(const std::atomic<bool> &done, DWORD ms)
{
	const ULONGLONG until = GetTickCount64() + ms;
	while (!done.load() && GetTickCount64() < until) {
		Sleep(10);
	}
}

// Asks a thread blocked in ReadFile/WriteFile on a pipe to give up, until it has ended, then joins it. Needed because
// a process the engine started may still hold the other end of the pipe after the engine itself has gone.
void cancelAndJoin(std::thread &t, const std::atomic<bool> &done, DWORD waitFirstMs)
{
	if (!t.joinable()) {
		return;
	}
	waitDone(done, waitFirstMs);
	while (!done.load()) {
		CancelSynchronousIo(static_cast<HANDLE>(t.native_handle()));
		Sleep(10);
	}
	t.join();
}

// One thread writes everything for the engine's stdin, so a slow or stuck engine never blocks the caller (the Qt thread).
class PipeWriter {
public:
	explicit PipeWriter(HANDLE pipe) : pipe_(pipe)
	{
		thread_ = std::thread([this] { run(); });
	}

	~PipeWriter() { shutdown(0); }

	bool enqueue(std::string bytes)
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (closed_ || broken_) {
			return false;
		}
		if (queuedBytes_ + bytes.size() > kWriteQueueLimit) {
			if (!overflowLogged_) {
				overflowLogged_ = true;
				blog(LOG_WARNING,
				     "[certifried-bridge] studio-engine is not reading its input; messages dropped");
			}
			return false;
		}
		queuedBytes_ += bytes.size();
		queue_.push_back(std::move(bytes));
		cv_.notify_one();
		return true;
	}

	// Stops accepting; what is queued is still written for up to waitMs, then the thread is stopped.
	void shutdown(DWORD waitMs)
	{
		{
			std::lock_guard<std::mutex> lock(mutex_);
			closed_ = true;
			cv_.notify_one();
		}
		cancelAndJoin(thread_, done_, waitMs);
		closeHandle(pipe_);
	}

private:
	void run()
	{
		try {
			loop();
		} catch (...) {
			std::lock_guard<std::mutex> lock(mutex_);
			broken_ = true;
			queue_.clear();
			queuedBytes_ = 0;
		}
		done_ = true;
	}

	void loop()
	{
		for (;;) {
			std::string next;
			{
				std::unique_lock<std::mutex> lock(mutex_);
				cv_.wait(lock, [this] { return closed_ || !queue_.empty(); });
				if (queue_.empty()) {
					break;
				}
				next = std::move(queue_.front());
				queue_.pop_front();
				queuedBytes_ -= next.size();
			}
			const char *p = next.data();
			std::size_t left = next.size();
			bool ok = true;
			while (left > 0) {
				DWORD wrote = 0;
				const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(left, 1u << 20));
				if (!WriteFile(pipe_, p, chunk, &wrote, nullptr)) {
					ok = false;
					break;
				}
				p += wrote;
				left -= wrote;
			}
			SecureZeroMemory(next.data(), next.size()); // the handshake carries the token and password
			if (!ok) {
				std::lock_guard<std::mutex> lock(mutex_);
				broken_ = true;
				queue_.clear();
				queuedBytes_ = 0;
				break;
			}
		}
	}

	HANDLE pipe_;
	std::thread thread_;
	std::atomic<bool> done_{false};
	std::mutex mutex_;
	std::condition_variable cv_;
	std::deque<std::string> queue_;
	std::size_t queuedBytes_ = 0;
	bool closed_ = false;
	bool broken_ = false;
	bool overflowLogged_ = false;
};

int obsLevel(const std::string &level)
{
	if (level == "error" || level == "warn" || level == "warning") {
		return LOG_WARNING;
	}
	if (level == "debug") {
		return LOG_DEBUG;
	}
	return LOG_INFO;
}

} // namespace

// <logs>\studio-engine-<date>.log: the engine's stderr, one timestamped line each, plus the bridge's start and exit
// lines. Lines holding a secret are refused; at most kEngineLogFileMax bytes a day; the newest kEngineLogFilesKept
// files are kept.
class EngineLog {
public:
	explicit EngineLog(fs::path dir) : dir_(std::move(dir)) {}
	~EngineLog() { closeHandle(file_); }

	// Never throws: a log line must never take down the thread that reads the engine.
	void write(std::string_view line, const std::vector<std::string> &secrets)
	{
		try {
			std::lock_guard<std::mutex> lock(mutex_);
			SYSTEMTIME t;
			GetLocalTime(&t);
			if (!open(t)) {
				return;
			}
			if (mentionsSecret(line, secrets)) {
				append(t, "[a line was withheld: it contained the session token or password]");
				return;
			}
			append(t, line);
		} catch (...) {
		}
	}

private:
	bool open(const SYSTEMTIME &t)
	{
		const std::string name = engineLogFileName(t.wYear, t.wMonth, t.wDay);
		if (file_ && name == name_) {
			return true;
		}
		closeHandle(file_);
		name_ = name;
		full_ = false;
		std::error_code ec;
		fs::create_directories(dir_, ec);
		file_ = CreateFileW((dir_ / fs::u8path(name)).c_str(), FILE_APPEND_DATA,
				    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
				    FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file_ == INVALID_HANDLE_VALUE) {
			file_ = nullptr;
			return false;
		}
		LARGE_INTEGER size{};
		GetFileSizeEx(file_, &size);
		written_ = static_cast<std::uintmax_t>(size.QuadPart);
		prune();
		return true;
	}

	void append(const SYSTEMTIME &t, std::string_view line)
	{
		if (full_) {
			return;
		}
		char stamp[32];
		std::snprintf(stamp, sizeof(stamp), "%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond,
			      t.wMilliseconds);
		std::string text(stamp);
		if (written_ + text.size() + line.size() + 1 > kEngineLogFileMax) {
			full_ = true;
			text += "[the log reached its daily limit; later lines are dropped]";
		} else {
			text.append(line.data(), line.size());
		}
		text += "\n";
		DWORD wrote = 0;
		WriteFile(file_, text.data(), static_cast<DWORD>(text.size()), &wrote, nullptr);
		written_ += wrote;
	}

	// Keeps the newest kEngineLogFilesKept studio-engine-*.log files (names sort by date).
	void prune()
	{
		std::vector<fs::path> files;
		std::error_code ec;
		for (fs::directory_iterator it(dir_, ec), end; !ec && it != end; it.increment(ec)) {
			const std::wstring n = it->path().filename().wstring();
			if (n.rfind(L"studio-engine-", 0) == 0 && n.size() > 4 && n.substr(n.size() - 4) == L".log") {
				files.push_back(it->path());
			}
		}
		if (files.size() <= kEngineLogFilesKept) {
			return;
		}
		std::sort(files.begin(), files.end());
		for (std::size_t i = 0; i + kEngineLogFilesKept < files.size(); ++i) {
			fs::remove(files[i], ec);
		}
	}

	fs::path dir_;
	std::mutex mutex_;
	HANDLE file_ = nullptr;
	std::string name_;
	std::uintmax_t written_ = 0;
	bool full_ = false;
};

namespace {

std::uint64_t exitTime(HANDLE process)
{
	FILETIME created{}, exited{}, kernel{}, user{};
	if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) {
		return 0;
	}
	return (static_cast<std::uint64_t>(exited.dwHighDateTime) << 32) | exited.dwLowDateTime;
}

// The long form of a path (8.3 names expanded), else the path as given.
std::wstring longPath(const std::wstring &p)
{
	if (p.empty()) {
		return p;
	}
	const DWORD n = GetLongPathNameW(p.c_str(), nullptr, 0);
	if (n == 0) {
		return p;
	}
	std::wstring out(n, L'\0');
	const DWORD got = GetLongPathNameW(p.c_str(), out.data(), n);
	if (got == 0 || got >= n) {
		return p;
	}
	out.resize(got);
	return out;
}

// R20 phase (a), until Task 2.10 moves Studio's own launches to the bridge: the job lets the engine's children break
// away, so after the engine exits, its own helpers (whisper-server, the BLE and input helpers) are ended here. Only
// processes whose parent is the engine, created while it ran, with an image inside studio-engine's folder or Studio's
// userData (engineHelpersToEnd); a program the user opened through Studio is never touched. The caller keeps a handle
// to the exited engine open for the whole sweep, so its pid cannot be given to another process meanwhile.
void endEngineHelpers(DWORD enginePid, std::uint64_t engineCreated, std::uint64_t engineExited,
		      const std::vector<std::wstring> &rawRoots)
{
	if (!enginePid || !engineCreated || !engineExited) {
		return;
	}
	std::vector<std::wstring> roots;
	for (const auto &r : rawRoots) {
		roots.push_back(longPath(r));
	}
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap == INVALID_HANDLE_VALUE) {
		return;
	}
	std::vector<ProcessEntry> children;
	PROCESSENTRY32W pe{};
	pe.dwSize = sizeof(pe);
	for (BOOL more = Process32FirstW(snap, &pe); more; more = Process32NextW(snap, &pe)) {
		if (pe.th32ParentProcessID != enginePid || pe.th32ProcessID == enginePid) {
			continue;
		}
		HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
		if (!h) {
			continue;
		}
		ProcessEntry e;
		e.pid = pe.th32ProcessID;
		e.parentPid = pe.th32ParentProcessID;
		e.created = creationTime(h);
		wchar_t image[MAX_PATH * 4];
		DWORD len = static_cast<DWORD>(std::size(image));
		if (QueryFullProcessImageNameW(h, 0, image, &len)) {
			e.image = longPath(std::wstring(image, len));
		}
		CloseHandle(h);
		children.push_back(std::move(e));
	}
	CloseHandle(snap);

	for (const std::uint32_t pid : engineHelpersToEnd(children, enginePid, engineCreated, engineExited, roots)) {
		const auto it = std::find_if(children.begin(), children.end(),
					     [pid](const ProcessEntry &e) { return e.pid == pid; });
		HANDLE h = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
		if (!h) {
			continue;
		}
		// The same process as in the snapshot (its own pid could be reused in between).
		if (it != children.end() && creationTime(h) == it->created) {
			TerminateProcess(h, 1);
			WaitForSingleObject(h, 2000);
			blog(LOG_INFO, "[certifried-bridge] ended a studio-engine helper (pid %u, %s)", pid,
			     safeU8(fs::path(it->image).filename()).c_str());
		}
		CloseHandle(h);
	}
}

} // namespace

// One running engine process and its pipes and threads.
struct EngineInstance {
	HANDLE job = nullptr;
	HANDLE process = nullptr;
	DWORD pid = 0;
	std::uint64_t created = 0; // the engine's creation time (FILETIME units), for picking its helpers
	HANDLE stdoutRead = nullptr;
	HANDLE stderrRead = nullptr;
	// Shared with the link's write function: a reply answered late on another thread (a dialog, the shell worker)
	// keeps the writer alive for as long as it writes, even while this instance is torn down. After shutdown()
	// enqueue() only returns false.
	std::shared_ptr<PipeWriter> writer;
	std::shared_ptr<HostLink> link;
	std::thread stdoutThread;
	std::thread stderrThread;
	std::atomic<bool> stdoutDone{false};
	std::atomic<bool> stderrDone{false};
	std::atomic<bool> stopReading{false};
	std::atomic<bool> protocolError{false};
	std::string token;
	std::vector<std::string> secrets;      // never logged
	std::vector<std::wstring> helperRoots; // engineDir and userData, for endEngineHelpers
	EngineLog *log = nullptr;              // the supervisor's; it outlives every instance
	bool ended = false;

	// Also on an exception path: the engine is ended, its helpers swept and the exit logged.
	~EngineInstance()
	{
		try {
			end(false, true);
		} catch (...) {
		}
		release(kDrainMs);
	}

	// After the engine exited (or must go): ends it through the job, stops this instance's threads, ends its own
	// helpers and logs how it ended. Runs once.
	void end(bool requested, bool afterError = false)
	{
		if (ended) {
			return;
		}
		ended = true;
		DWORD code = STILL_ACTIVE;
		const bool exited = process && WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
		if (exited) {
			GetExitCodeProcess(process, &code);
		}
		// Our own handle keeps the engine's pid from being reused until the helper sweep is done.
		HANDLE keep = nullptr;
		if (process) {
			DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &keep, 0, FALSE,
					DUPLICATE_SAME_ACCESS);
		}
		release(kDrainMs); // ends the engine through its job if it still runs
		std::uint64_t exitedAt = 0;
		if (keep) {
			if (!exited) {
				GetExitCodeProcess(keep, &code);
			}
			exitedAt = exitTime(keep);
		}
		try {
			endEngineHelpers(pid, created, exitedAt, helperRoots);
		} catch (...) {
			blog(LOG_WARNING, "[certifried-bridge] studio-engine's helpers could not be checked");
		}
		if (keep) {
			CloseHandle(keep);
		}

		const std::string how = afterError      ? "was stopped after an error in the bridge"
					: requested     ? (exited ? "quit" : "was closed after the 5 s wait")
					: protocolError ? "was stopped after a protocol error"
							: "exited unexpectedly";
		if (log) {
			log->write("--- studio-engine " + how + " (code " + std::to_string(code) + ") ---", {});
		}
		blog(requested ? LOG_INFO : LOG_WARNING, "[certifried-bridge] studio-engine %s (code %lu)", how.c_str(),
		     code);
	}

	// Ends the engine (through its job) and stops every thread and handle of this instance. Safe to call twice.
	// drainMs: how long the readers may take the engine's last output first.
	void release(DWORD drainMs)
	{
		if (link) {
			link->close();
		}
		if (job) {
			TerminateJobObject(job, 1);
		}
		if (process) {
			WaitForSingleObject(process, 5000);
		}
		if (writer) {
			writer->shutdown(0);
		}
		// Let the readers take what the engine wrote before it ended (its last stderr lines), then stop them: a
		// program the engine started may still hold the pipes open, so they may never see the end by themselves.
		if (stdoutThread.joinable()) {
			waitDone(stdoutDone, drainMs);
		}
		if (stderrThread.joinable()) {
			waitDone(stderrDone, drainMs);
		}
		stopReading = true;
		cancelAndJoin(stdoutThread, stdoutDone, 0);
		cancelAndJoin(stderrThread, stderrDone, 0);
		closeHandle(stdoutRead);
		closeHandle(stderrRead);
		closeHandle(job); // only now: a reader's protocol-error path uses it
		closeHandle(process);
		if (!token.empty()) {
			SecureZeroMemory(token.data(), token.size());
			token.clear();
		}
	}
};

bool Supervisor::filesPresent(const EngineConfig &config)
{
	std::error_code ec;
	return fs::is_regular_file(nodeExe(config.engineDir), ec) &&
	       fs::is_regular_file(engineMain(config.engineDir), ec);
}

Supervisor::Supervisor(EngineConfig config, Callbacks callbacks)
	: config_(std::move(config)),
	  callbacks_(std::move(callbacks)),
	  log_(std::make_unique<EngineLog>(config_.logsDir))
{
	stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

Supervisor::~Supervisor()
{
	stop(std::chrono::milliseconds(0));
	HANDLE e = static_cast<HANDLE>(stopEvent_);
	closeHandle(e);
	stopEvent_ = nullptr;
}

void Supervisor::start()
{
	if (thread_.joinable() || stopRequested_) {
		return;
	}
	thread_ = std::thread([this] { run(); });
}

void Supervisor::stop(std::chrono::milliseconds grace)
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (!stopRequested_.exchange(true)) {
			grace_ = grace;
			if (current_ && current_->link) {
				current_->link->sendEvent("host.quit");
			}
		}
	}
	if (stopEvent_) {
		SetEvent(static_cast<HANDLE>(stopEvent_));
	}
	if (thread_.joinable()) {
		thread_.join();
	}
}

bool Supervisor::sendEvent(const std::string &event, const json &data)
{
	std::lock_guard<std::mutex> lock(mutex_);
	return current_ && current_->link && current_->link->sendEvent(event, data);
}

bool Supervisor::request(const std::string &method, const json &params, HostLink::Done done)
{
	std::shared_ptr<HostLink> link;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (current_) {
			link = current_->link;
		}
	}
	// Outside the lock: a failed write never calls back, and a reply is delivered on the reader thread.
	return link && link->request(method, params, std::move(done));
}

bool Supervisor::sendPcm(float level, const std::int16_t *samples)
{
	std::lock_guard<std::mutex> lock(mutex_);
	return current_ && current_->link && current_->link->sendPcm(level, samples);
}

EngineStatus Supervisor::status() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return status_;
}

std::string Supervisor::token() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return current_ ? current_->token : std::string();
}

int Supervisor::jobHolds(std::uint32_t pid) const
{
	std::lock_guard<std::mutex> lock(mutex_); // the job is closed only after current_ is cleared (run())
	if (!current_ || !current_->job || pid == 0) {
		return -1;
	}
	HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!proc) {
		return -1;
	}
	BOOL in = FALSE;
	const BOOL ok = IsProcessInJob(proc, current_->job, &in);
	CloseHandle(proc);
	return ok ? (in ? 1 : 0) : -1;
}

void Supervisor::setStatus(EngineState state, int httpPort, std::string text, std::uint32_t pid)
{
	EngineStatus s;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		status_.state = state;
		status_.httpPort = httpPort;
		status_.text = std::move(text);
		status_.pid = pid;
		s = status_;
	}
	if (callbacks_.status) {
		try {
			callbacks_.status(s);
		} catch (...) {
		}
	}
}

// The engine's first start imports Electron Studio's settings (a long copy) when it has no import marker yet and
// Electron Studio's folder exists (engine-main.js, step 4). Only decides which "please wait" text is shown.
bool Supervisor::importLikely() const
{
	std::error_code ec;
	if (fs::exists(config_.userData / L".electron-import.json", ec)) {
		return false;
	}
	// As the engine finds it: %APPDATA% (inherited by the engine), else the Roaming known folder.
	fs::path roaming;
	wchar_t env[MAX_PATH * 2];
	const DWORD n = GetEnvironmentVariableW(L"APPDATA", env, static_cast<DWORD>(std::size(env)));
	if (n > 0 && n < std::size(env)) {
		roaming = env;
	} else {
		PWSTR known = nullptr;
		if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, nullptr, &known))) {
			roaming = known;
		}
		CoTaskMemFree(known);
	}
	return !roaming.empty() && fs::is_directory(roaming / L"CertiFried Studio", ec);
}

void Supervisor::run()
{
	// Clears current_ when the instance goes, also when an exception unwinds past it (declared after the instance, so
	// it runs first): sendEvent() and token() never see a destroyed instance.
	struct CurrentGuard {
		Supervisor &s;
		~CurrentGuard()
		{
			std::lock_guard<std::mutex> lock(s.mutex_);
			s.current_ = nullptr;
		}
	};

	bool first = true;
	while (!stopRequested_) {
		// Nothing may escape this thread (std::terminate would end OBS). An unexpected error counts as a failure.
		try {
			if (first) {
				setStatus(EngineState::Starting, 0, importLikely() ? kImportingText : kStartingText, 0);
			}
			std::unique_ptr<EngineInstance> instance = launch(first);
			first = false;
			if (instance) {
				CurrentGuard guard{*this};
				backoff_.started();
				bool quitNow = false;
				{
					std::lock_guard<std::mutex> lock(mutex_);
					current_ = instance.get();
					status_.pid = instance->pid;
					quitNow =
						stopRequested_; // stop() came while it was starting: it missed host.quit
				}
				if (quitNow) {
					instance->link->sendEvent("host.quit");
				}

				HANDLE waits[2] = {instance->process, static_cast<HANDLE>(stopEvent_)};
				const DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
				if (w == WAIT_OBJECT_0 + 1) {
					WaitForSingleObject(instance->process, static_cast<DWORD>(grace_.count()));
				}
				const bool requested = stopRequested_;
				{
					std::lock_guard<std::mutex> lock(mutex_);
					current_ = nullptr;
				}
				finish(*instance, requested);
				instance.reset();
				if (requested) {
					break;
				}
			}
		} catch (...) {
			first = false;
			blog(LOG_WARNING, "[certifried-bridge] studio-engine supervision hit an error; restarting it");
		}
		if (stopRequested_) {
			break;
		}

		try {
			if (failures_.record() && callbacks_.notice) {
				SYSTEMTIME t;
				GetLocalTime(&t);
				callbacks_.notice(
					"Studio stopped unexpectedly 3 times in the last 10 minutes. It keeps restarting "
					"by itself, and your stream and recording are not affected.\n\nThe details are "
					"in logs\\" +
					engineLogFileName(t.wYear, t.wMonth, t.wDay) +
					" in the CertiFried Studio settings folder (File > Show Settings Folder).");
			}
		} catch (...) {
		}
		const auto delay = backoff_.next();
		setStatus(EngineState::Restarting, 0, kRestartingText, 0);
		blog(LOG_INFO, "[certifried-bridge] studio-engine restarts in %lld s",
		     static_cast<long long>(delay.count() / 1000));
		if (WaitForSingleObject(static_cast<HANDLE>(stopEvent_), static_cast<DWORD>(delay.count())) ==
		    WAIT_OBJECT_0) {
			break;
		}
	}
	setStatus(EngineState::Stopped, 0, kStoppedText, 0);
}

std::unique_ptr<EngineInstance> Supervisor::launch(bool first)
{
	const fs::path node = nodeExe(config_.engineDir);
	if (!filesPresent(config_)) {
		blog(LOG_WARNING, "[certifried-bridge] studio-engine files are missing; not started");
		return nullptr;
	}

	auto inst = std::make_unique<EngineInstance>();
	inst->token = newToken();
	if (!tokenShapeOk(inst->token)) {
		blog(LOG_WARNING,
		     "[certifried-bridge] studio-engine: no random token (BCryptGenRandom failed); not started");
		return nullptr;
	}

	Handshake hs;
	hs.userData = safeU8(config_.userData);
	hs.resourcesPath = safeU8(config_.engineDir);
	hs.appVersion = config_.appVersion;
	hs.hostExe = safeU8(config_.hostExe);
	if (hs.userData.empty() || hs.resourcesPath.empty()) {
		blog(LOG_WARNING,
		     "[certifried-bridge] studio-engine: its folders cannot be named in UTF-8; not started");
		return nullptr;
	}
	hs.obs = obsFromWebsocketConfig(readSmallFile(config_.wsConfig));
	hs.token = inst->token;
	inst->secrets.push_back(inst->token);
	if (hs.obs.password.size() >= 6) { // a shorter one would refuse ordinary log lines
		inst->secrets.push_back(hs.obs.password);
	}
	if (hs.obs.port == 0) {
		blog(LOG_WARNING,
		     "[certifried-bridge] studio-engine: no websocket port in obs-websocket's config.json");
	}

	// Pipes: the child's ends are inheritable (and passed in an explicit handle list), ours are not.
	SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
	HANDLE inRead = nullptr, inWrite = nullptr, outRead = nullptr, outWrite = nullptr, errRead = nullptr,
	       errWrite = nullptr;
	auto closeAll = [&] {
		for (HANDLE *h : {&inRead, &inWrite, &outRead, &outWrite, &errRead, &errWrite}) {
			closeHandle(*h);
		}
	};
	if (!CreatePipe(&inRead, &inWrite, &sa, kPipeBuffer) || !CreatePipe(&outRead, &outWrite, &sa, kPipeBuffer) ||
	    !CreatePipe(&errRead, &errWrite, &sa, kPipeBuffer) ||
	    !SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0) ||
	    !SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0) ||
	    !SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0)) {
		blog(LOG_WARNING, "[certifried-bridge] studio-engine: pipes failed (%lu)", GetLastError());
		closeAll();
		return nullptr;
	}

	inst->job = CreateJobObjectW(nullptr, nullptr);
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
	// KILL_ON_JOB_CLOSE: the engine never outlives the app. BREAKAWAY_OK, not SILENT_BREAKAWAY_OK (R20 phase b, Task
	// 2.10b): every process the engine starts stays in the job (Node never asks for CREATE_BREAKAWAY_FROM_JOB), so
	// Studio's own helpers (whisper-server, the input and Bluetooth helpers) end with the engine, also when it dies hard.
	// The user's programs (Studio's "open app" voice commands, "Run a program", Explorer, a browser) are started by the
	// app itself through shell.open / shell.launch / shell.runScript (host-shell.cpp), outside the job, so they survive
	// an engine restart or the app's exit, as with Electron Studio. endEngineHelpers() stays as a safety net.
	// DIE_ON_UNHANDLED_EXCEPTION: no crash dialog.
	limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK |
						  JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
	if (!inst->job ||
	    !SetInformationJobObject(inst->job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
		blog(LOG_WARNING, "[certifried-bridge] studio-engine: job object failed (%lu)", GetLastError());
		closeAll();
		closeHandle(inst->job);
		return nullptr;
	}

	SIZE_T attrSize = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
	std::vector<unsigned char> attrBuf(attrSize);
	auto *attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
	HANDLE inherit[3] = {inRead, outWrite, errWrite};
	const bool attrsInit = InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize);
	const bool attrsOk = attrsInit && UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
								    inherit, sizeof(inherit), nullptr, nullptr);

	STARTUPINFOEXW si{};
	si.StartupInfo.cb = sizeof(si);
	si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	si.StartupInfo.hStdInput = inRead;
	si.StartupInfo.hStdOutput = outWrite;
	si.StartupInfo.hStdError = errWrite;
	si.lpAttributeList = attrs;

	std::wstring cmd = L"\"" + node.wstring() + L"\" \"app\\src\\engine\\engine-main.js\"";
	std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
	cmdBuf.push_back(L'\0');
	std::vector<wchar_t> env = engineEnvironment();

	PROCESS_INFORMATION pi{};
	const BOOL created = attrsOk &&
			     CreateProcessW(node.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
					    CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT |
						    CREATE_UNICODE_ENVIRONMENT,
					    env.empty() ? nullptr : env.data(), config_.engineDir.c_str(),
					    &si.StartupInfo, &pi);
	const DWORD createError = created ? 0 : GetLastError();
	if (attrsInit) { // also when the update failed
		DeleteProcThreadAttributeList(attrs);
	}
	closeHandle(inRead);
	closeHandle(outWrite);
	closeHandle(errWrite);
	if (!created) {
		blog(LOG_WARNING, "[certifried-bridge] studio-engine could not start (%lu)", createError);
		closeAll();
		closeHandle(inst->job);
		return nullptr;
	}
	if (!AssignProcessToJobObject(inst->job, pi.hProcess)) {
		blog(LOG_WARNING, "[certifried-bridge] studio-engine: could not join its job (%lu); not started",
		     GetLastError());
		TerminateProcess(pi.hProcess, 1);
		WaitForSingleObject(pi.hProcess, 5000);
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		closeAll();
		closeHandle(inst->job);
		return nullptr;
	}
	inst->process = pi.hProcess;
	inst->pid = pi.dwProcessId;
	inst->created = creationTime(pi.hProcess);
	inst->helperRoots = {config_.engineDir.wstring(), config_.userData.wstring()};
	inst->log = log_.get();
	inst->stdoutRead = outRead;
	inst->stderrRead = errRead;
	outRead = errRead = nullptr;

	inst->writer = std::make_shared<PipeWriter>(inWrite);
	inWrite = nullptr;
	inst->writer->enqueue(handshakeLine(hs));
	SecureZeroMemory(hs.token.data(), hs.token.size());
	SecureZeroMemory(hs.obs.password.data(), hs.obs.password.size());

	EngineInstance *raw = inst.get();
	std::shared_ptr<PipeWriter> writer = inst->writer;
	HostLink::Handlers handlers;
	handlers.request = [this](const std::string &method, const json &params, Reply reply) {
		// Once the app is closing, answer at once here on the reader thread: the Qt thread is waiting for the engine
		// to quit, so a request sent there would only be answered when the engine is gone.
		if (stopRequested_) {
			reply.fail("host_stopping", "the app is closing");
		} else if (callbacks_.request) {
			callbacks_.request(method, params, std::move(reply));
		} else {
			reply.fail("unknown_method", "unknown method " + method);
		}
	};
	handlers.event = [this, raw](const std::string &event, const json &data) {
		onEngineEvent(*raw, event, data);
	};
	handlers.protocolError = [raw](const std::string &code) {
		blog(LOG_WARNING, "[certifried-bridge] studio-engine broke the link (%s); restarting it", code.c_str());
		raw->protocolError = true;
		TerminateJobObject(raw->job, 1);
	};
	handlers.warning = [](const std::string &m) {
		blog(LOG_WARNING, "[certifried-bridge] %s", m.c_str());
	};
	inst->link = HostLink::create([writer](std::string frame) { return writer->enqueue(std::move(frame)); },
				      std::move(handlers));

	// Thread bodies never let an exception out (std::terminate would end OBS, and the stream with it). The text of
	// an exception is never logged: it could quote what the engine sent.
	inst->stdoutThread = std::thread([raw] {
		try {
			std::vector<char> buf(64 * 1024);
			while (!raw->stopReading) {
				DWORD got = 0;
				if (!ReadFile(raw->stdoutRead, buf.data(), static_cast<DWORD>(buf.size()), &got,
					      nullptr) ||
				    got == 0) {
					break;
				}
				try {
					raw->link->push(buf.data(), got);
				} catch (...) {
					blog(LOG_WARNING,
					     "[certifried-bridge] a message from studio-engine could not be handled");
				}
			}
		} catch (...) {
			blog(LOG_WARNING, "[certifried-bridge] studio-engine's output reader stopped on an error");
		}
		raw->stdoutDone = true;
	});
	EngineLog *log = log_.get();
	inst->stderrThread = std::thread([raw, log] {
		try {
			std::vector<char> buf(16 * 1024);
			LineSplitter lines;
			auto sink = [raw, log](std::string_view line, bool tooLong) {
				log->write(tooLong ? std::string_view("[a line over 16 KiB was dropped]") : line,
					   raw->secrets);
			};
			while (!raw->stopReading) {
				DWORD got = 0;
				if (!ReadFile(raw->stderrRead, buf.data(), static_cast<DWORD>(buf.size()), &got,
					      nullptr) ||
				    got == 0) {
					break;
				}
				lines.push(buf.data(), got, sink);
			}
			lines.finish(sink);
		} catch (...) {
			blog(LOG_WARNING,
			     "[certifried-bridge] studio-engine's error-output reader stopped on an error");
		}
		raw->stderrDone = true;
	});

	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);

	log_->write("--- studio-engine started (pid " + std::to_string(inst->pid) + ") ---", {});
	blog(LOG_INFO, "[certifried-bridge] studio-engine started (pid %lu)%s", inst->pid,
	     first ? "" : " after a restart");
	return inst;
}

void Supervisor::finish(EngineInstance &inst, bool requested)
{
	inst.end(requested);
}

void Supervisor::onEngineEvent(EngineInstance &inst, const std::string &event, const json &data)
{
	if (event == "engine.log") {
		const EngineLogMessage log = parseEngineLog(data);
		const std::string &level = log.level;
		std::string message = log.message;
		if (mentionsSecret(message, inst.secrets)) {
			blog(LOG_WARNING, "[certifried-bridge] an engine.log message was withheld (it held a secret)");
			return;
		}
		if (message.size() > kEngineLogMessageMax) {
			message.resize(kEngineLogMessageMax);
			message += "…";
		}
		blog(obsLevel(level), "[studio-engine] %s", message.c_str());
		return;
	}
	if (event == "engine.ready") {
		const int port = parseReadyPort(data);
		blog(LOG_INFO, "[certifried-bridge] studio-engine ready (pid %lu, page port %d)", inst.pid, port);
		setStatus(EngineState::Ready, port, std::string(), inst.pid);
		if (callbacks_.ready) {
			callbacks_.ready(port, inst.token);
		}
	}
	if (callbacks_.event) {
		callbacks_.event(event, data);
	}
}

} // namespace cf
