#include "services/link-pipe.hpp"

#include "services/service-rules.hpp"
#include "services/win-text.hpp"

#include <obs-module.h>

#include <sddl.h>
#include <shlobj.h>

#include <atomic>
#include <filesystem>
#include <thread>
#include <vector>

namespace cf {

namespace {

namespace fs = std::filesystem;

// Electron Studio's uninstall entry (electron-builder's GUID for its appId), per user and per machine.
constexpr wchar_t kElectronUninstallKey[] =
	L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\941b546e-d3e3-5c37-8fea-e68245ddaa46";

constexpr DWORD kReadTimeoutMs = 2000;
constexpr DWORD kLinkGapMs = 200;

std::wstring readString(HKEY root, const wchar_t *subkey, const wchar_t *value, DWORD flags = 0)
{
	DWORD bytes = 0;
	if (RegGetValueW(root, subkey, value, RRF_RT_REG_SZ | flags, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
	    bytes == 0 || bytes > 64 * 1024) {
		return std::wstring();
	}
	std::vector<wchar_t> buf(bytes / sizeof(wchar_t) + 1, L'\0');
	DWORD size = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
	if (RegGetValueW(root, subkey, value, RRF_RT_REG_SZ | flags, nullptr, buf.data(), &size) != ERROR_SUCCESS) {
		return std::wstring();
	}
	buf.back() = L'\0';
	return std::wstring(buf.data());
}

bool fileExists(const std::wstring &path)
{
	if (path.empty()) {
		return false;
	}
	std::error_code ec;
	return fs::is_regular_file(fs::path(path), ec);
}

std::wstring exeOf(const std::wstring &command)
{
	std::wstring exe;
	return toWide(commandExe(toUtf8(command)), exe) ? exe : std::wstring();
}

std::string setValue(HKEY key, const wchar_t *name, const std::wstring &data)
{
	const LSTATUS st = RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(data.c_str()),
					  static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)));
	return st == ERROR_SUCCESS ? std::string() : "error " + std::to_string(st);
}

// A security descriptor for the pipe: this user only; Low-integrity programs may not write.
struct PipeSecurity {
	PSECURITY_DESCRIPTOR sd = nullptr;
	~PipeSecurity()
	{
		if (sd) {
			LocalFree(sd);
		}
	}
	bool make(bool withLabel)
	{
		HANDLE token = nullptr;
		if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
			return false;
		}
		std::vector<BYTE> buf(256);
		DWORD len = 0;
		bool ok = GetTokenInformation(token, TokenUser, buf.data(), static_cast<DWORD>(buf.size()), &len) != 0;
		if (!ok && GetLastError() == ERROR_INSUFFICIENT_BUFFER && len > 0 && len < 64 * 1024) {
			buf.resize(len);
			ok = GetTokenInformation(token, TokenUser, buf.data(), static_cast<DWORD>(buf.size()), &len) !=
			     0;
		}
		CloseHandle(token);
		if (!ok) {
			return false;
		}
		LPWSTR sid = nullptr;
		if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buf.data())->User.Sid, &sid)) {
			return false;
		}
		// Owner: this user's SID, set explicitly (an elevated token would otherwise make Administrators the owner).
		// The second copy (rule D02 cf_forward_link) writes only to a pipe owned by its own user SID.
		std::wstring sddl = L"O:" + std::wstring(sid) + L"D:P(A;;GA;;;" + std::wstring(sid) + L")";
		LocalFree(sid);
		if (withLabel) {
			sddl += L"S:(ML;;NW;;;ME)";
		}
		return ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd,
									    nullptr) != 0;
	}
};

} // namespace

std::wstring readLinkCommand(const std::wstring &classesKey)
{
	const std::wstring sub = classesKey + L"\\shell\\open\\command";
	return readString(HKEY_CURRENT_USER, sub.c_str(), nullptr);
}

std::string writeLinkRegistration(const std::wstring &exe, const std::wstring &classesKey)
{
	std::wstring command;
	if (exe.empty() || !toWide(linkCommand(toUtf8(exe)), command)) {
		return "the app's path is not usable";
	}
	HKEY key = nullptr;
	LSTATUS st = RegCreateKeyExW(HKEY_CURRENT_USER, classesKey.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
				     nullptr);
	if (st != ERROR_SUCCESS) {
		return "Windows could not register the links (error " + std::to_string(st) + ")";
	}
	std::string failed = setValue(key, nullptr, L"URL:certifried-studio");
	if (failed.empty()) {
		failed = setValue(key, L"URL Protocol", L"");
	}
	RegCloseKey(key);
	if (!failed.empty()) {
		return "Windows could not register the links (" + failed + ")";
	}
	const std::wstring sub = classesKey + L"\\shell\\open\\command";
	st = RegCreateKeyExW(HKEY_CURRENT_USER, sub.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
	if (st != ERROR_SUCCESS) {
		return "Windows could not register the links (error " + std::to_string(st) + ")";
	}
	failed = setValue(key, nullptr, command);
	RegCloseKey(key);
	return failed.empty() ? std::string() : "Windows could not register the links (" + failed + ")";
}

bool electronStudioInstalled(const std::wstring &currentCommand)
{
	// Its uninstall entry, per user (the normal install) or per machine (64- and 32-bit views).
	struct Root {
		HKEY root;
		DWORD flags;
	};
	for (const Root &r :
	     {Root{HKEY_CURRENT_USER, 0u}, Root{HKEY_LOCAL_MACHINE, static_cast<DWORD>(RRF_SUBKEY_WOW6464KEY)},
	      Root{HKEY_LOCAL_MACHINE, static_cast<DWORD>(RRF_SUBKEY_WOW6432KEY)}}) {
		if (fileExists(exeOf(readString(r.root, kElectronUninstallKey, L"UninstallString", r.flags)))) {
			return true;
		}
	}
	// Its default folder (%LOCALAPPDATA%\Programs = FOLDERID_UserProgramFiles).
	PWSTR programs = nullptr;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_UserProgramFiles, KF_FLAG_DEFAULT, nullptr, &programs))) {
		const bool found = fileExists(std::wstring(programs) + L"\\CertiFried Studio\\CertiFried Studio.exe");
		CoTaskMemFree(programs);
		if (found) {
			return true;
		}
	} else {
		CoTaskMemFree(programs);
	}
	// The links already point at it, wherever it is.
	const std::wstring exe = exeOf(currentCommand);
	return isElectronStudioExe(toUtf8(exe)) && fileExists(exe);
}

void registerLinksAtStart(const std::wstring &exe, bool portable)
{
	const std::wstring current = readLinkCommand();
	const std::string ours = linkCommand(toUtf8(exe));
	const bool electron = !portable && electronStudioInstalled(current);
	if (!shouldRegisterLinksAtStart(toUtf8(current), ours, electron, portable)) {
		blog(LOG_INFO, "[certifried-bridge] certifried-studio links: %s",
		     portable   ? "not registered by a portable copy"
		     : electron ? "left to Electron Studio (installed); Studio's \"register links\" takes them over"
				: "already open in this app");
		return;
	}
	const std::string failed = writeLinkRegistration(exe);
	blog(failed.empty() ? LOG_INFO : LOG_WARNING, "[certifried-bridge] certifried-studio links: %s",
	     failed.empty() ? "now open in this app" : failed.c_str());
}

std::wstring currentLinkPipeName()
{
	DWORD session = 0;
	if (!ProcessIdToSessionId(GetCurrentProcessId(), &session)) {
		return std::wstring();
	}
	std::string sid;
	HANDLE token = nullptr;
	if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
		alignas(TOKEN_USER) BYTE buf[512];
		DWORD len = 0;
		LPWSTR text = nullptr;
		if (GetTokenInformation(token, TokenUser, buf, sizeof(buf), &len) &&
		    ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buf)->User.Sid, &text)) {
			sid = toUtf8(text);
			LocalFree(text);
		}
		CloseHandle(token);
	}
	std::wstring name;
	return toWide(linkPipeName(sid, session), name) ? name : std::wstring();
}

void addLinkMethods(HostMethods &methods, std::wstring exe)
{
	methods.add("app.registerLinks", [exe](const nlohmann::json &, Reply reply) {
		const std::string failed = writeLinkRegistration(exe);
		blog(failed.empty() ? LOG_INFO : LOG_WARNING, "[certifried-bridge] certifried-studio links: %s",
		     failed.empty() ? "now open in this app (Studio asked)" : failed.c_str());
		reply.ok(nlohmann::json{{"registered", failed.empty()}});
	});
}

// ── the pipe ──

struct LinkPipe::State {
	OnLink onLink;
	HANDLE pipe = INVALID_HANDLE_VALUE;
	HANDLE stopEvent = nullptr;
	HANDLE ioEvent = nullptr;
	std::atomic<bool> done{false};
	std::thread thread;
	// The pipe thread's own: dropped messages not yet in the log, and when the last such line was written.
	unsigned unlogged = 0;
	ULONGLONG lastDropLog = 0;

	~State()
	{
		if (pipe != INVALID_HANDLE_VALUE) {
			CloseHandle(pipe);
		}
		if (stopEvent) {
			CloseHandle(stopEvent);
		}
		if (ioEvent) {
			CloseHandle(ioEvent);
		}
	}

	// Waits for an overlapped call; false when stopped or `timeoutMs` passed (the call is then cancelled).
	bool wait(OVERLAPPED &ov, DWORD timeoutMs, DWORD &bytes, DWORD &error)
	{
		HANDLE waits[2] = {ioEvent, stopEvent};
		const DWORD w = WaitForMultipleObjects(2, waits, FALSE, timeoutMs);
		if (w != WAIT_OBJECT_0) {
			CancelIoEx(pipe, &ov);
			GetOverlappedResult(pipe, &ov, &bytes, TRUE);
			error = ERROR_OPERATION_ABORTED;
			return false;
		}
		error = GetOverlappedResult(pipe, &ov, &bytes, FALSE) ? 0 : GetLastError();
		return true;
	}

	bool stopped() const { return WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0; }

	// Waits for a client; false when stopped. While dropped messages wait to be counted in the log, it wakes when
	// their 200 ms are up and logs the count, so the end of a burst is never left out.
	bool waitConnect(OVERLAPPED &ov, DWORD &bytes, DWORD &error)
	{
		HANDLE waits[2] = {ioEvent, stopEvent};
		for (;;) {
			DWORD timeout = INFINITE;
			if (unlogged) {
				const ULONGLONG elapsed = GetTickCount64() - lastDropLog;
				timeout = elapsed >= kLinkGapMs ? 0 : static_cast<DWORD>(kLinkGapMs - elapsed);
			}
			const DWORD w = WaitForMultipleObjects(2, waits, FALSE, timeout);
			if (w == WAIT_TIMEOUT) {
				flushDropped();
				continue;
			}
			if (w != WAIT_OBJECT_0) {
				CancelIoEx(pipe, &ov);
				GetOverlappedResult(pipe, &ov, &bytes, TRUE);
				error = ERROR_OPERATION_ABORTED;
				return false;
			}
			error = GetOverlappedResult(pipe, &ov, &bytes, FALSE) ? 0 : GetLastError();
			return true;
		}
	}

	// The messages dropped since the last line, if any.
	void flushDropped()
	{
		if (unlogged) {
			blog(LOG_INFO,
			     "[certifried-bridge] %u more messages on the link pipe were not certifried-studio links; "
			     "dropped",
			     unlogged);
			unlogged = 0;
			lastDropLog = GetTickCount64();
		}
	}

	// Something that was not a link: one log line each kLinkGapMs at most, naming how many went without one (the
	// rest are counted by flushDropped when the burst ends or the pipe stops).
	void dropped()
	{
		const ULONGLONG now = GetTickCount64();
		if (lastDropLog != 0 && now - lastDropLog < kLinkGapMs) {
			++unlogged;
			return;
		}
		if (unlogged) {
			blog(LOG_INFO,
			     "[certifried-bridge] a message on the link pipe was not a certifried-studio link; dropped "
			     "(%u more dropped since the last line)",
			     unlogged);
		} else {
			blog(LOG_INFO,
			     "[certifried-bridge] a message on the link pipe was not a certifried-studio link; "
			     "dropped");
		}
		lastDropLog = now;
		unlogged = 0;
	}

	void serve()
	{
		std::vector<char> buf(kMaxLinkBytes + 1);
		while (!stopped()) {
			OVERLAPPED ov{};
			ov.hEvent = ioEvent;
			ResetEvent(ioEvent);
			DWORD bytes = 0, error = 0;
			if (!ConnectNamedPipe(pipe, &ov)) {
				error = GetLastError();
				if (error == ERROR_IO_PENDING) {
					if (!waitConnect(ov, bytes, error)) {
						break; // stopped
					}
				} else if (error == ERROR_PIPE_CONNECTED) {
					error = 0;
				}
			}
			if (error != 0) {
				DisconnectNamedPipe(pipe);
				if (WaitForSingleObject(stopEvent, 1000) == WAIT_OBJECT_0) {
					break;
				}
				continue;
			}

			// One message per connection.
			OVERLAPPED rv{};
			rv.hEvent = ioEvent;
			ResetEvent(ioEvent);
			bytes = 0;
			error = 0;
			if (!ReadFile(pipe, buf.data(), static_cast<DWORD>(buf.size()), &bytes, &rv)) {
				error = GetLastError();
				if (error == ERROR_IO_PENDING) {
					wait(rv, kReadTimeoutMs, bytes, error);
				}
			}
			std::string url;
			if (error == 0 && bytes > 0 && bytes <= kMaxLinkBytes) {
				url.assign(buf.data(), bytes);
			}
			DisconnectNamedPipe(pipe);
			if (stopped()) {
				break;
			}
			if (url.empty() || !isStudioLink(url)) {
				dropped();
				continue;
			}
			try {
				onLink(url);
			} catch (...) {
				blog(LOG_WARNING, "[certifried-bridge] handing on a link failed");
			}
			if (WaitForSingleObject(stopEvent, kLinkGapMs) == WAIT_OBJECT_0) {
				break;
			}
		}
		flushDropped();
		done = true;
	}
};

LinkPipe::LinkPipe(OnLink onLink) : state_(std::make_shared<State>())
{
	state_->onLink = std::move(onLink);
}

LinkPipe::~LinkPipe()
{
	stop();
}

bool LinkPipe::start(const std::wstring &pipeName)
{
	State &s = *state_;
	if (s.thread.joinable() || s.pipe != INVALID_HANDLE_VALUE) {
		return true;
	}
	s.stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	s.ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	if (!s.stopEvent || !s.ioEvent) {
		blog(LOG_WARNING, "[certifried-bridge] the link pipe could not be made; links reach only a new start");
		return false;
	}
	DWORD lastError = 0;
	for (const bool withLabel : {true, false}) {
		PipeSecurity security;
		if (!security.make(withLabel)) {
			lastError = GetLastError();
			continue;
		}
		SECURITY_ATTRIBUTES sa{sizeof(sa), security.sd, FALSE};
		s.pipe = CreateNamedPipeW(
			pipeName.c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
			PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 0,
			static_cast<DWORD>(kMaxLinkBytes + 1), 0, &sa);
		if (s.pipe != INVALID_HANDLE_VALUE) {
			break;
		}
		lastError = GetLastError();
		if (lastError == ERROR_ACCESS_DENIED || lastError == ERROR_PIPE_BUSY) {
			break; // the name is taken (another copy of the app, or another program): not a label problem
		}
	}
	if (s.pipe == INVALID_HANDLE_VALUE) {
		const bool taken = lastError == ERROR_ACCESS_DENIED || lastError == ERROR_PIPE_BUSY;
		blog(LOG_WARNING,
		     "[certifried-bridge] the link pipe could not be made (error %lu%s); links reach only a new start",
		     lastError, taken ? ", its name is taken" : "");
		return false;
	}
	auto keep = state_;
	s.thread = std::thread([keep] {
		try {
			keep->serve();
		} catch (...) {
			keep->done = true;
		}
	});
	blog(LOG_INFO, "[certifried-bridge] listening for certifried-studio links");
	return true;
}

void LinkPipe::stop()
{
	State &s = *state_;
	if (!s.thread.joinable()) {
		return;
	}
	SetEvent(s.stopEvent);
	const ULONGLONG until = GetTickCount64() + 1000;
	while (!s.done && GetTickCount64() < until) {
		Sleep(5);
	}
	if (s.done) {
		s.thread.join();
	} else {
		s.thread.detach(); // it owns its state (keep); the pipe closes when the state goes
	}
}

} // namespace cf
