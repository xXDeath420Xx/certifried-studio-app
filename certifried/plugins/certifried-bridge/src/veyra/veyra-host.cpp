#include "loopback-http.hpp" // certifried/shared; before <windows.h> (it brings <winsock2.h>)

#include "veyra/veyra-host.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <bcrypt.h>
#include <tlhelp32.h>

#include <fstream>
#include <vector>

namespace cf::veyra {

namespace fs = std::filesystem;
using std::chrono::milliseconds;

namespace {

constexpr auto kLookupReuse = milliseconds(5000);
constexpr auto kRunningReuse = milliseconds(60000);
constexpr auto kBadPathRetry = milliseconds(10000);

void closeHandle(HANDLE &h)
{
	if (h && h != INVALID_HANDLE_VALUE) {
		CloseHandle(h);
	}
	h = nullptr;
}

bool randomBytes(unsigned char *out, ULONG n)
{
	return BCRYPT_SUCCESS(BCryptGenRandom(nullptr, out, n, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

std::string utf8(const std::wstring &w)
{
	if (w.empty()) {
		return {};
	}
	const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
	std::string s(n > 0 ? static_cast<std::size_t>(n) : 0, '\0');
	if (n > 0) {
		WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
	}
	return s;
}

std::wstring wide(const std::string &s)
{
	if (s.empty()) {
		return {};
	}
	const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
	if (n <= 0) {
		return {};
	}
	std::wstring w(static_cast<std::size_t>(n), L'\0');
	MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), w.data(), n);
	return w;
}

std::wstring regString(HKEY root, const wchar_t *key, const wchar_t *value, REGSAM view)
{
	wchar_t buf[1100]{};
	DWORD bytes = sizeof(buf) - sizeof(wchar_t);
	HKEY h = nullptr;
	if (RegOpenKeyExW(root, key, 0, KEY_QUERY_VALUE | view, &h) != ERROR_SUCCESS) {
		return {};
	}
	DWORD type = 0;
	const LSTATUS st = RegQueryValueExW(h, value, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &bytes);
	RegCloseKey(h);
	if (st != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
		return {};
	}
	return std::wstring(buf, wcsnlen(buf, bytes / sizeof(wchar_t)));
}

// Running Veyra windows and launchers (the person's install, as Windows names its program).
std::vector<fs::path> runningVeyraPrograms()
{
	std::vector<fs::path> out;
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap == INVALID_HANDLE_VALUE) {
		return out;
	}
	PROCESSENTRY32W pe{sizeof(pe)};
	for (BOOL ok = Process32FirstW(snap, &pe); ok && out.size() < 8; ok = Process32NextW(snap, &pe)) {
		if (CompareStringOrdinal(pe.szExeFile, -1, L"veyra_qml_ui.exe", -1, TRUE) != CSTR_EQUAL &&
		    CompareStringOrdinal(pe.szExeFile, -1, L"Veyra.exe", -1, TRUE) != CSTR_EQUAL) {
			continue;
		}
		HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
		if (!p) {
			continue;
		}
		wchar_t path[MAX_PATH * 4]{};
		DWORD n = static_cast<DWORD>(std::size(path));
		if (QueryFullProcessImageNameW(p, 0, path, &n)) {
			out.emplace_back(std::wstring(path, n));
		}
		CloseHandle(p);
	}
	CloseHandle(snap);
	return out;
}

} // namespace

struct VeyraHost::Child {
	HANDLE job = nullptr;
	HANDLE process = nullptr;
	uint32_t pid = 0;
	int port = 0;
	std::string session, token;
	bool quitAsked = false;
	~Child()
	{
		if (job) {
			TerminateJobObject(job, 1);
		}
		closeHandle(process);
		closeHandle(job);
		SecureZeroMemory(token.data(), token.size());
	}
};

VeyraHost::VeyraHost(HostConfig config, HostCallbacks callbacks)
	: config_(std::move(config)), callbacks_(std::move(callbacks)),
	  demand_(config_.wantedFor, config_.idleQuit, config_.unseenQuit)
{
	thread_ = std::thread([this] { run(); });
}

VeyraHost::~VeyraHost()
{
	stop();
}

milliseconds VeyraHost::now() const
{
	return std::chrono::duration_cast<milliseconds>(std::chrono::steady_clock::now() - epoch_);
}

void VeyraHost::log(const std::string &line) const
{
	if (callbacks_.log) {
		try {
			callbacks_.log(line);
		} catch (...) {
		}
	}
}

uint32_t VeyraHost::childPid() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return child_ ? child_->pid : 0;
}

std::string VeyraHost::ensure()
{
	try {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (stopping_) {
				HostView v;
				v.state = "off";
				return hostJson(v);
			}
			const milliseconds t = now();
			const bool wasWanted = demand_.isWanted(t);
			demand_.wanted(t);
			if (!child_ && state_ == "off") {
				state_ = "starting";
			}
			if (!wasWanted) {
				wake_.notify_all();
			}
		}
		return view(true);
	} catch (...) {
		return R"({"state":"failed","text":"Veyra could not be started."})";
	}
}

std::string VeyraHost::info()
{
	try {
		bool look = false;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			look = now() - lookupAt_ > kLookupReuse;
		}
		if (look) {
			auto found = findInstall();
			std::lock_guard<std::mutex> lock(mutex_);
			lookupAt_ = now();
			lookup_ = std::move(found);
		}
		return view(false);
	} catch (...) {
		return R"({"state":"failed","text":"Veyra's install could not be checked."})";
	}
}

void VeyraHost::setAppUsed(bool used)
{
	std::lock_guard<std::mutex> lock(mutex_);
	demand_.appUsed(used);
}

std::filesystem::path VeyraHost::headlessLog() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	const std::optional<VeyraInstall> &in = child_ ? childInstall_ : lookup_;
	return in && !in->dataDir.empty() ? in->dataDir / L"headless.log" : std::filesystem::path();
}

std::string VeyraHost::tokenForScrub() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return child_ ? child_->token : std::string();
}

std::string VeyraHost::view(bool withSecrets)
{
	std::error_code ec;
	const bool exe = fs::is_regular_file(config_.exe, ec);
	std::lock_guard<std::mutex> lock(mutex_);
	HostView v;
	v.install = child_ ? childInstall_ : lookup_;
	if (!exe) {
		v.state = "no_exe";
	} else if (child_ && child_->port) {
		v.state = "ready";
		if (withSecrets) {
			v.port = child_->port;
			v.session = child_->session;
			v.token = child_->token;
		}
	} else {
		v.state = state_ == "ready" ? "starting" : state_;
		v.text = text_;
	}
	return hostJson(v);
}

namespace {

// The install a chosen folder names: the install folder itself, its versions\<version> folder, or a program in it.
std::optional<VeyraInstall> installFromChoice(const fs::path &chosen)
{
	if (auto in = installAt(chosen)) {
		return in;
	}
	for (const fs::path &p : {chosen / L"veyra_qml_ui.exe", chosen}) {
		if (const fs::path r = rootFromProgram(p); !r.empty()) {
			if (auto in = installAt(r)) {
				return in;
			}
		}
	}
	return std::nullopt;
}

std::string readPathFile(const fs::path &file)
{
	if (file.empty()) {
		return {};
	}
	std::ifstream in(file, std::ios::binary);
	std::string text(1025, '\0');
	in.read(text.data(), 1024);
	text.resize(static_cast<std::size_t>(in.gcount()));
	return text.size() >= 1024 ? std::string() : text;
}

bool writePathFile(const fs::path &file, const fs::path &value)
{
	std::error_code ec;
	fs::create_directories(file.parent_path(), ec);
	const fs::path tmp = file.wstring() + L".tmp";
	{
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		out << utf8(value.wstring());
		if (!out) {
			return false;
		}
	}
	fs::rename(tmp, file, ec);
	if (ec) {
		fs::remove(tmp, ec);
		return false;
	}
	return true;
}

} // namespace

fs::path VeyraHost::overrideFolder() const
{
	const std::string text = readPathFile(config_.overrideFile);
	return text.empty() ? fs::path() : fs::path(wide(text));
}

bool VeyraHost::setOverrideFolder(const fs::path &chosen, std::string &why)
{
	const auto in = installFromChoice(chosen);
	if (!in) {
		why = "This folder is not a Veyra install. Choose the folder that holds Veyra.exe.";
		return false;
	}
	const std::string problem = pathProblem(in->dataDir, in->versionDir, config_.appDir, config_.refusedDirs);
	if (!problem.empty()) {
		why = "Veyra cannot be used from this folder: " + problem + ".";
		return false;
	}
	if (config_.overrideFile.empty() || !writePathFile(config_.overrideFile, in->root)) {
		why = "The choice could not be saved.";
		return false;
	}
	log("veyra: install folder chosen in the app");
	installChanged();
	return true;
}

void VeyraHost::clearOverride()
{
	std::error_code ec;
	if (!config_.overrideFile.empty()) {
		fs::remove(config_.overrideFile, ec);
	}
	installChanged();
}

// The person picked another install (or none): look again now; a child running from another install restarts.
void VeyraHost::installChanged()
{
	auto found = findInstall();
	std::lock_guard<std::mutex> lock(mutex_);
	lookupAt_ = now();
	lookup_ = found;
	nextStart_ = milliseconds(0);
	if (child_ && childInstall_ && (!found || found->versionDir != childInstall_->versionDir)) {
		restartChild_ = true;
	}
	wake_.notify_all();
}

// The running Veyra programs, listed again at most once a minute. Whoever asks while the list is being made gets the last one.
std::vector<fs::path> VeyraHost::runningPrograms()
{
	{
		std::lock_guard<std::mutex> lock(runningMutex_);
		const milliseconds t = now();
		if (t - runningAt_ < kRunningReuse) {
			return running_;
		}
		runningAt_ = t;
	}
	std::vector<fs::path> list = runningVeyraPrograms();
	std::lock_guard<std::mutex> lock(runningMutex_);
	running_ = list;
	return list;
}

std::optional<VeyraInstall> VeyraHost::findInstall()
{
	// The app's own folder picker's choice (bridge config, never scene data).
	std::optional<VeyraInstall> found;
	if (const fs::path chosen = overrideFolder(); !chosen.empty()) {
		if ((found = installFromChoice(chosen))) {
			return found;
		}
	}
	if (!config_.skipMachineLookups) {
		std::vector<fs::path> autos;
		// Veyra's own "Start Veyra when you sign in to Windows" (veyra-fork src/ui/LoginStartup.h).
		const std::wstring run = regString(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
						   L"Veyra", 0);
		if (!run.empty()) {
			autos.push_back(rootFromProgram(programFromCommand(run)));
		}
		for (const auto &p : runningPrograms()) {
			autos.push_back(rootFromProgram(p));
		}
		for (const auto &name : uninstallKeyNames()) {
			const std::wstring key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" + name;
			for (HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
				for (REGSAM view : {KEY_WOW64_64KEY, KEY_WOW64_32KEY}) {
					const std::wstring loc = regString(root, key.c_str(), L"InstallLocation", view);
					if (!loc.empty()) {
						autos.emplace_back(loc);
					}
				}
			}
		}
		wchar_t local[MAX_PATH]{};
		if (GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH) && local[0]) {
			autos.push_back(fs::path(local) / L"Programs" / L"Veyra (NVIDIA)");
			autos.push_back(fs::path(local) / L"Programs" / L"Veyra (AMD)");
		}
		for (const auto &r : autos) {
			if (r.empty()) {
				continue;
			}
			if ((found = installAt(r))) {
				// Remembered, so a portable Veyra seen running once is still found after it closed.
				if (!config_.memoryFile.empty() && rememberedRoot() != found->root) {
					writePathFile(config_.memoryFile, found->root);
				}
				return found;
			}
		}
	}
	const fs::path remembered = rememberedRoot();
	return remembered.empty() ? std::nullopt : installAt(remembered);
}

fs::path VeyraHost::rememberedRoot() const
{
	const std::string text = readPathFile(config_.memoryFile);
	return text.empty() ? fs::path() : fs::path(wide(text));
}

bool VeyraHost::launch(const VeyraInstall &install)
{
	auto child = std::make_unique<Child>();
	unsigned char sessionBytes[8], tokenBytes[32];
	if (!randomBytes(sessionBytes, sizeof(sessionBytes)) || !randomBytes(tokenBytes, sizeof(tokenBytes))) {
		std::lock_guard<std::mutex> lock(mutex_);
		text_ = "Veyra could not be started.";
		return false;
	}
	child->session = sessionFromBytes(sessionBytes);
	child->token = tokenFromBytes(tokenBytes);
	SecureZeroMemory(tokenBytes, sizeof(tokenBytes));

	HeadlessArgs args;
	args.exe = config_.exe;
	args.session = child->session;
	args.dataDir = install.dataDir;
	args.runtimeRoot = install.versionDir;
	args.parentPid = config_.parentPid ? config_.parentPid : GetCurrentProcessId();
	std::wstring cmd = headlessCommandLine(args);

	SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
	HANDLE inRead = nullptr, inWrite = nullptr, outRead = nullptr, outWrite = nullptr;
	HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
	auto closeAll = [&] {
		for (HANDLE *h : {&inRead, &inWrite, &outRead, &outWrite, &nul}) {
			closeHandle(*h);
		}
	};
	if (nul == INVALID_HANDLE_VALUE || !CreatePipe(&inRead, &inWrite, &sa, 4096) ||
	    !CreatePipe(&outRead, &outWrite, &sa, 4096) || !SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0) ||
	    !SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0)) {
		log("veyra-headless: pipes failed (" + std::to_string(GetLastError()) + ")");
		closeAll();
		return false;
	}

	child->job = CreateJobObjectW(nullptr, nullptr);
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
	limits.BasicLimitInformation.LimitFlags =
		JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
	if (!child->job || !SetInformationJobObject(child->job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
		log("veyra-headless: job object failed (" + std::to_string(GetLastError()) + ")");
		closeAll();
		return false;
	}

	SIZE_T attrSize = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
	std::vector<unsigned char> attrBuf(attrSize);
	auto *attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
	HANDLE inherit[3] = {inRead, outWrite, nul};
	const bool attrsInit = InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize);
	const bool attrsOk = attrsInit && UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit,
								    sizeof(inherit), nullptr, nullptr);
	STARTUPINFOEXW si{};
	si.StartupInfo.cb = sizeof(si);
	si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	si.StartupInfo.hStdInput = inRead;
	si.StartupInfo.hStdOutput = outWrite;
	si.StartupInfo.hStdError = nul;
	si.lpAttributeList = attrs;

	std::vector<wchar_t> env;
	if (wchar_t *block = GetEnvironmentStringsW()) {
		env = childEnvironment(block);
		FreeEnvironmentStringsW(block);
	}
	std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
	cmdBuf.push_back(L'\0');
	const fs::path cwd = config_.exe.parent_path();
	PROCESS_INFORMATION pi{};
	const BOOL created = attrsOk && CreateProcessW(config_.exe.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
						       CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT |
							       CREATE_UNICODE_ENVIRONMENT,
						       env.empty() ? nullptr : env.data(), cwd.c_str(), &si.StartupInfo, &pi);
	const DWORD createError = created ? 0 : GetLastError();
	if (attrsInit) {
		DeleteProcThreadAttributeList(attrs);
	}
	closeHandle(inRead);
	closeHandle(outWrite);
	closeHandle(nul);
	if (!created) {
		log("veyra-headless could not start (" + std::to_string(createError) + ")");
		closeAll();
		return false;
	}
	if (!AssignProcessToJobObject(child->job, pi.hProcess)) {
		log("veyra-headless: could not join its job (" + std::to_string(GetLastError()) + "); not started");
		TerminateProcess(pi.hProcess, 1);
		WaitForSingleObject(pi.hProcess, 5000);
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		closeAll();
		return false;
	}
	child->process = pi.hProcess;
	child->pid = pi.dwProcessId;
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	++starts_;
	log("veyra-headless started (pid " + std::to_string(child->pid) + ", Veyra " + install.version + " " +
	    install.flavor + ")");

	// The token: one line on stdin, then stdin closes.
	std::string line = child->token + "\n";
	DWORD written = 0;
	const BOOL wrote = WriteFile(inWrite, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
	SecureZeroMemory(line.data(), line.size());
	closeHandle(inWrite);
	if (!wrote) {
		log("veyra-headless: the token could not be passed");
		closeAll();
		return false; // ~Child ends it through the job
	}

	// The ready line on stdout, within readyTimeout; stop() and the child's exit end the wait.
	std::string ready;
	const auto until = std::chrono::steady_clock::now() + config_.readyTimeout;
	bool gotLine = false;
	while (std::chrono::steady_clock::now() < until && !gotLine) {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (stopping_) {
				closeAll();
				return false;
			}
		}
		DWORD avail = 0;
		if (!PeekNamedPipe(outRead, nullptr, 0, nullptr, &avail, nullptr)) {
			break; // the child closed stdout (or ended) without a line
		}
		if (!avail) {
			Sleep(20);
			continue;
		}
		char buf[256];
		DWORD got = 0;
		if (!ReadFile(outRead, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) || !got) {
			break;
		}
		for (DWORD i = 0; i < got; ++i) {
			if (buf[i] == '\n') {
				gotLine = true;
				break;
			}
			ready += buf[i];
		}
		if (ready.size() > 4096) {
			break;
		}
	}
	closeAll();
	const ReadyLine r = gotLine ? parseReadyLine(ready) : ReadyLine{};
	if (!r.ok) {
		const std::string why = !gotLine ? std::string("no ready line") : r.error.empty() ? "a broken ready line" : r.error;
		log("veyra-headless did not start: " + why);
		std::lock_guard<std::mutex> lock(mutex_);
		text_ = "Veyra could not be started.";
		return false; // ~Child ends it through the job
	}
	child->port = r.port;
	log("veyra-headless ready on 127.0.0.1:" + std::to_string(r.port));
	std::lock_guard<std::mutex> lock(mutex_);
	childInstall_ = install;
	child_ = std::move(child);
	text_.clear();
	return true;
}

// Ends the running child: POST /quit when `ask`, up to quitGrace for it to end, then its job is closed.
void VeyraHost::endChild(bool ask)
{
	std::unique_ptr<Child> child;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		child = std::move(child_);
		childInstall_.reset();
	}
	if (!child) {
		return;
	}
	child->quitAsked = true;
	if (ask && child->port) {
		const std::string empty;
		cf_http::request(child->port, "POST", "/quit", child->token, &empty, 1000);
	}
	if (WaitForSingleObject(child->process, static_cast<DWORD>(config_.quitGrace.count())) != WAIT_OBJECT_0) {
		log("veyra-headless did not end in time; ended");
	}
	DWORD code = 0;
	GetExitCodeProcess(child->process, &code);
	log("veyra-headless ended (exit code " + std::to_string(code) + ")");
	// ~Child closes the job (kills whatever is left).
}

void VeyraHost::stop()
{
	std::lock_guard<std::mutex> stopLock(stopMutex_);
	{
		std::lock_guard<std::mutex> lock(mutex_);
		stopping_ = true;
		wake_.notify_all();
	}
	if (thread_.joinable()) {
		thread_.join();
	}
	endChild(true);
}

void VeyraHost::run()
{
	try {
		std::unique_lock<std::mutex> lock(mutex_);
		while (!stopping_) {
			wake_.wait_for(lock, milliseconds(500));
			if (stopping_) {
				break;
			}
			const milliseconds t = now();
			const bool wanted = demand_.isWanted(t);
			const bool idle = demand_.idle(t);

			if (child_) {
				if (WaitForSingleObject(child_->process, 0) == WAIT_OBJECT_0) {
					DWORD code = 0;
					GetExitCodeProcess(child_->process, &code);
					child_.reset();
					childInstall_.reset();
					lock.unlock();
					log("veyra-headless ended by itself (exit code " + std::to_string(code) + ")");
					const bool notice = failures_.record();
					const milliseconds delay = backoff_.next();
					lock.lock();
					state_ = "starting";
					text_.clear();
					nextStart_ = now() + delay;
					if (notice && callbacks_.notice) {
						lock.unlock();
						try {
							callbacks_.notice("Veyra stopped unexpectedly a few times and was started "
									  "again. Your stream and recording are not affected.");
						} catch (...) {
						}
						lock.lock();
					}
					continue;
				}
				if (restartChild_) {
					restartChild_ = false;
					lock.unlock();
					log("veyra-headless: another Veyra install was chosen; restarting it");
					endChild(true);
					lock.lock();
					state_ = "starting";
					nextStart_ = milliseconds(0);
					continue;
				}
				if (idle) {
					lock.unlock();
					log("veyra-headless: not used for a while; asking it to quit (its graphics memory is free then)");
					endChild(true);
					lock.lock();
					state_ = "off";
					continue;
				}
			}

			if (!child_ && wanted && t >= nextStart_) {
				restartChild_ = false;
				bool reuse = t - lookupAt_ <= kLookupReuse;
				std::optional<VeyraInstall> install = lookup_;
				lock.unlock();
				if (!reuse && install) {
					// The picture is needed now: no new search while the install is where it was (its files are
					// read again, so an update of Veyra is seen). info() keeps searching.
					install = installAt(install->root);
					reuse = install.has_value();
				}
				if (!reuse) {
					install = findInstall();
				}
				std::error_code ec;
				const bool exe = fs::is_regular_file(config_.exe, ec);
				lock.lock();
				if (stopping_) {
					break;
				}
				if (!reuse) {
					lookupAt_ = now();
					lookup_ = install;
				}
				if (!exe) {
					state_ = "no_exe";
					continue;
				}
				if (!install) {
					state_ = "no_install";
					continue;
				}
				const std::string problem =
					pathProblem(install->dataDir, install->versionDir, config_.appDir, config_.refusedDirs);
				if (!problem.empty()) {
					state_ = "failed";
					text_ = "Veyra cannot be used from this folder: " + problem + ".";
					nextStart_ = now() + kBadPathRetry;
					continue;
				}
				state_ = "starting";
				text_.clear();
				backoff_.started();
				lock.unlock();
				const bool ok = launch(*install);
				bool notice = false;
				milliseconds delay{0};
				if (!ok) {
					notice = failures_.record();
					delay = backoff_.next();
				}
				lock.lock();
				if (ok) {
					state_ = "ready";
				} else {
					state_ = "failed";
					nextStart_ = now() + delay;
					if (notice && callbacks_.notice) {
						lock.unlock();
						try {
							callbacks_.notice("Veyra could not be started a few times in a row. Your "
									  "stream and recording are not affected.");
						} catch (...) {
						}
						lock.lock();
					}
				}
			}
		}
	} catch (...) {
		log("veyra-headless: the supervisor stopped after an error");
	}
}

} // namespace cf::veyra
