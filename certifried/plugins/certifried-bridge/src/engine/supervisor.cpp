#include "engine/supervisor.hpp"

#include "engine/engine-config.hpp"
#include "engine/frame.hpp"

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
		done_ = true;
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

	void write(std::string_view line, const std::vector<std::string> &secrets)
	{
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
			const std::string n = it->path().filename().u8string();
			if (n.rfind("studio-engine-", 0) == 0 && n.size() > 4 && n.substr(n.size() - 4) == ".log") {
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

// One running engine process and its pipes and threads.
struct EngineInstance {
	HANDLE job = nullptr;
	HANDLE process = nullptr;
	DWORD pid = 0;
	HANDLE stdoutRead = nullptr;
	HANDLE stderrRead = nullptr;
	std::unique_ptr<PipeWriter> writer;
	std::shared_ptr<HostLink> link;
	std::thread stdoutThread;
	std::thread stderrThread;
	std::atomic<bool> stdoutDone{false};
	std::atomic<bool> stderrDone{false};
	std::atomic<bool> stopReading{false};
	std::atomic<bool> protocolError{false};
	std::string token;
	std::vector<std::string> secrets; // never logged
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
		callbacks_.status(s);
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
	bool first = true;
	while (!stopRequested_) {
		if (first) {
			setStatus(EngineState::Starting, 0, importLikely() ? kImportingText : kStartingText, 0);
		}
		std::unique_ptr<EngineInstance> instance = launch(first);
		first = false;
		if (instance) {
			backoff_.started();
			bool quitNow = false;
			{
				std::lock_guard<std::mutex> lock(mutex_);
				current_ = instance.get();
				status_.pid = instance->pid;
				quitNow = stopRequested_; // stop() came while it was starting: it missed host.quit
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
	hs.userData = config_.userData.u8string();
	hs.resourcesPath = config_.engineDir.u8string();
	hs.appVersion = config_.appVersion;
	hs.hostExe = config_.hostExe.u8string();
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
	// KILL_ON_JOB_CLOSE: the engine never outlives the app. SILENT_BREAKAWAY_OK: programs the engine starts for the
	// user (Studio's "open app" voice commands, Explorer, a browser) are not in the job, so they survive an engine
	// restart or the app's exit, as they did with Electron Studio. DIE_ON_UNHANDLED_EXCEPTION: no crash dialog.
	limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
						  JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK |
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
	bool attrsOk = InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize) &&
		       UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit),
						 nullptr, nullptr);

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
	if (attrsOk) {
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
	inst->stdoutRead = outRead;
	inst->stderrRead = errRead;
	outRead = errRead = nullptr;

	inst->writer = std::make_unique<PipeWriter>(inWrite);
	inWrite = nullptr;
	inst->writer->enqueue(handshakeLine(hs));
	SecureZeroMemory(hs.token.data(), hs.token.size());
	SecureZeroMemory(hs.obs.password.data(), hs.obs.password.size());

	EngineInstance *raw = inst.get();
	PipeWriter *writer = inst->writer.get();
	HostLink::Handlers handlers;
	handlers.request = [this](const std::string &method, const json &params, Reply reply) {
		if (callbacks_.request) {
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

	inst->stdoutThread = std::thread([raw] {
		std::vector<char> buf(64 * 1024);
		while (!raw->stopReading) {
			DWORD got = 0;
			if (!ReadFile(raw->stdoutRead, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) ||
			    got == 0) {
				break;
			}
			raw->link->push(buf.data(), got);
		}
		raw->stdoutDone = true;
	});
	EngineLog *log = log_.get();
	inst->stderrThread = std::thread([raw, log] {
		std::vector<char> buf(16 * 1024);
		LineSplitter lines;
		auto sink = [raw, log](std::string_view line, bool tooLong) {
			log->write(tooLong ? std::string_view("[a line over 16 KiB was dropped]") : line, raw->secrets);
		};
		while (!raw->stopReading) {
			DWORD got = 0;
			if (!ReadFile(raw->stderrRead, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) ||
			    got == 0) {
				break;
			}
			lines.push(buf.data(), got, sink);
		}
		lines.finish(sink);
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
	DWORD code = STILL_ACTIVE;
	const bool exited = WaitForSingleObject(inst.process, 0) == WAIT_OBJECT_0;
	if (exited) {
		GetExitCodeProcess(inst.process, &code);
	}
	inst.link->close();
	// The job ends the engine if it is still running (the handle is closed below, once no reader can use it).
	TerminateJobObject(inst.job, 1);
	WaitForSingleObject(inst.process, 5000);
	if (!exited) {
		GetExitCodeProcess(inst.process, &code);
	}

	inst.writer->shutdown(0);
	// Let the readers take what the engine wrote before it ended (its last stderr lines), then stop them: a program
	// the engine started may still hold the pipes open, so they may never see the end by themselves.
	waitDone(inst.stdoutDone, kDrainMs);
	waitDone(inst.stderrDone, kDrainMs);
	inst.stopReading = true;
	cancelAndJoin(inst.stdoutThread, inst.stdoutDone, 0);
	cancelAndJoin(inst.stderrThread, inst.stderrDone, 0);
	closeHandle(inst.stdoutRead);
	closeHandle(inst.stderrRead);
	closeHandle(inst.job);
	closeHandle(inst.process);

	const std::string how =
		requested ? (exited ? "quit" : "was closed after the 5 s wait")
			  : (inst.protocolError ? "was stopped after a protocol error" : "exited unexpectedly");
	log_->write("--- studio-engine " + how + " (code " + std::to_string(code) + ") ---", {});
	blog(requested ? LOG_INFO : LOG_WARNING, "[certifried-bridge] studio-engine %s (code %lu)", how.c_str(), code);
	SecureZeroMemory(inst.token.data(), inst.token.size());
}

void Supervisor::onEngineEvent(EngineInstance &inst, const std::string &event, const json &data)
{
	if (event == "engine.log") {
		const std::string level = data.is_object() ? data.value("level", std::string("info")) : "info";
		std::string message = data.is_object() && data.contains("message") && data["message"].is_string()
					      ? data["message"].get<std::string>()
					      : std::string();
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
		const int port = data.is_object() && data.contains("httpPort") && data["httpPort"].is_number_integer()
					 ? data["httpPort"].get<int>()
					 : 0;
		blog(LOG_INFO, "[certifried-bridge] studio-engine ready (pid %lu, page port %d)", inst.pid, port);
		setStatus(EngineState::Ready, port, std::string(), inst.pid);
	}
	if (callbacks_.event) {
		callbacks_.event(event, data);
	}
}

} // namespace cf
