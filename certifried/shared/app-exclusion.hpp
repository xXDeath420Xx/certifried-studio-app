#pragma once

// The app and CertiFried Studio for your own OBS (the Electron app) never run at the same time (Task 2.11, spec 3).
// Header-only, so rule M01 (frontend/utility/platform-windows.cpp, included by a relative path) and the bridge's unit
// test (tests/app-exclusion-test.cpp) use the very same code. Windows only; no Qt, no libobs.
//
// Electron Studio 0.2.32 (desktop/studio/src/main/exclusive.js) claims Local\CertiFriedStudio-Electron, then refuses
// to start while OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\CertiFriedStudio-App") succeeds. The app may run elevated
// (GPU priority) while Electron Studio does not: an elevated creator's default DACL would deny the unelevated
// OpenMutexW, which then says "absent" and both would run. So the app's mutex gets an explicit security descriptor:
// owner = this user, DACL (protected) = SYNCHRONIZE for this user only. Elevated and unelevated tokens of one user
// carry the same user SID, and SYNCHRONIZE is not a write right, so a High integrity label does not block it either.
// The other way round, an elevated Electron Studio's mutex denies us: ERROR_ACCESS_DENIED counts as "running".

#include <windows.h>
#include <sddl.h>
#include <wtsapi32.h>

#include <string>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "wtsapi32.lib")

namespace cf_exclusion {

constexpr const wchar_t *kAppMutex = L"Local\\CertiFriedStudio-App";
constexpr const wchar_t *kElectronMutex = L"Local\\CertiFriedStudio-Electron";
constexpr const wchar_t *kElectronImage = L"CertiFried Studio.exe";

// "O:<sid>D:P(A;;0x00100000;;;<sid>)": owner this user; protected DACL; SYNCHRONIZE (0x00100000) for this user only.
inline std::wstring appMutexSddl(const std::wstring &userSid)
{
	return L"O:" + userSid + L"D:P(A;;0x00100000;;;" + userSid + L")";
}

// This process's user SID as a string ("S-1-5-21-..."), empty on failure.
inline std::wstring currentUserSid()
{
	HANDLE token = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
		return {};
	}
	std::wstring out;
	DWORD size = 0;
	GetTokenInformation(token, TokenUser, nullptr, 0, &size);
	if (size > 0 && size < 4096) {
		std::string buffer(size, '\0');
		if (GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
			wchar_t *text = nullptr;
			if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buffer.data())->User.Sid, &text)) {
				out = text;
				LocalFree(text);
			}
		}
	}
	CloseHandle(token);
	return out;
}

// Creates (or opens, when another copy of the app made it) `name` with appMutexSddl. Only SYNCHRONIZE is asked for:
// the handle is just held, never waited on. nullptr on failure, with GetLastError() in *error.
inline HANDLE createAppMutex(const wchar_t *name, DWORD *error)
{
	*error = ERROR_SUCCESS;
	const std::wstring sid = currentUserSid();
	if (sid.empty()) {
		*error = GetLastError() ? GetLastError() : ERROR_INVALID_SID;
		return nullptr;
	}
	PSECURITY_DESCRIPTOR sd = nullptr;
	if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(appMutexSddl(sid).c_str(), SDDL_REVISION_1, &sd,
								  nullptr)) {
		*error = GetLastError();
		return nullptr;
	}
	SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
	HANDLE h = CreateMutexExW(&sa, name, 0, SYNCHRONIZE);
	if (!h) {
		*error = GetLastError();
	}
	LocalFree(sd);
	return h;
}

// True when Electron Studio's mutex exists: it opens, or it exists but this token may not open it (an elevated
// Electron Studio's default DACL), ERROR_ACCESS_DENIED.
inline bool mutexPresent(const wchar_t *name)
{
	HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, name);
	if (h) {
		CloseHandle(h);
		return true;
	}
	return GetLastError() == ERROR_ACCESS_DENIED;
}

// True when a process with exactly this image name (case-insensitive) runs in Windows session `session`. Uses
// WTSEnumerateProcessesW, which needs no handle to the process, so an elevated one is seen too.
inline bool processInSession(const wchar_t *image, DWORD session)
{
	PWTS_PROCESS_INFOW info = nullptr;
	DWORD count = 0;
	if (!WTSEnumerateProcessesW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &info, &count)) {
		return false;
	}
	bool found = false;
	for (DWORD i = 0; i < count && !found; ++i) {
		found = info[i].SessionId == session && info[i].pProcessName &&
			_wcsicmp(info[i].pProcessName, image) == 0;
	}
	WTSFreeMemory(info);
	return found;
}

inline DWORD currentSession()
{
	DWORD session = 0;
	return ProcessIdToSessionId(GetCurrentProcessId(), &session) ? session : 0xFFFFFFFF;
}

// Electron Studio runs in this Windows session: its mutex (0.2.32 and later) or its process (0.2.31 and older have no
// mutex). Our own certifried-studio.exe never matches kElectronImage.
inline bool electronStudioRunning()
{
	if (mutexPresent(kElectronMutex)) {
		return true;
	}
	const DWORD session = currentSession();
	return session != 0xFFFFFFFF && processInSession(kElectronImage, session);
}

} // namespace cf_exclusion
