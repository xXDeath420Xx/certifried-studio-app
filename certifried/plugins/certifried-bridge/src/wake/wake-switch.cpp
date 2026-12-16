#include "wake/wake-switch.hpp"

#include "services/login-item.hpp" // kRunKey
#include "services/win-text.hpp"
#include "updater/detached-start.hpp"
#include "wake/wake-config.hpp"

#include <shlobj.h>

// The property key below is defined in this file (selectany), as in audio/wasapi-out.cpp.
#include <initguid.h>

#include <objbase.h>
#include <mmdeviceapi.h>
#include <propkeydef.h>

// After propkeydef.h (DEFINE_PROPERTYKEY).
#include <functiondiscoverykeys_devpkey.h>

#include <obs-module.h>

#include <QString>
#include <QStringList>

#include <initializer_list>
#include <system_error>

namespace cf {

namespace fs = std::filesystem;

namespace {

constexpr int kMaxListenerWindows = 16;

std::string logPath(const fs::path &p)
{
	const std::string s = toUtf8(p.wstring());
	return s.empty() ? std::string("(path not shown)") : s;
}

// The app runs as administrator through UAC (the performance guard's "Restart elevated"): a program it starts would
// be too. With UAC off (no split token) everything runs as the user anyway, as the Run value starts it.
bool runningElevatedByUac()
{
	HANDLE token = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
		return false;
	}
	TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
	DWORD size = 0;
	const bool full = GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size) != FALSE &&
			  type == TokenElevationTypeFull;
	CloseHandle(token);
	return full;
}

bool listenerRunning()
{
	if (HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, kWakeMutex)) {
		CloseHandle(mutex);
		return true;
	}
	return false;
}

// Never fails the switch: the Run value starts it at the next sign-in in any case. True only when it was not started
// because the app runs as administrator (the person is told; the other cases are only logged).
bool startListener(const fs::path &appDir)
{
	const fs::path exe = wakeExePath(appDir);
	std::error_code ec;
	if (!fs::is_regular_file(exe, ec)) {
		blog(LOG_WARNING,
		     "[certifried-bridge] voice open: the listener is not in this build (%s); it starts at sign-in once it "
		     "is installed",
		     logPath(exe).c_str());
		return false;
	}
	if (listenerRunning()) {
		blog(LOG_INFO, "[certifried-bridge] voice open: the listener already runs");
		return false;
	}
	if (runningElevatedByUac()) {
		blog(LOG_INFO,
		     "[certifried-bridge] voice open: the app runs as administrator, so the listener is not started "
		     "from it; it starts at the next sign-in");
		return true;
	}
	qint64 pid = -1;
	if (startDetachedNoInherit(QString::fromStdWString(exe.wstring()), QStringList(),
				   QString::fromStdWString(exe.parent_path().wstring()), &pid)) {
		blog(LOG_INFO, "[certifried-bridge] voice open: the listener started (pid %lld)", (long long)pid);
	} else {
		blog(LOG_WARNING, "[certifried-bridge] voice open: the listener could not be started (%s)",
		     logPath(exe).c_str());
	}
	return false;
}

// A polite quit: WM_CLOSE to every window of the listener's class (a hidden top-level window, or a message-only one).
void quitListener()
{
	int asked = 0;
	for (HWND parent : {static_cast<HWND>(nullptr), HWND_MESSAGE}) {
		HWND w = nullptr;
		for (int i = 0; i < kMaxListenerWindows; ++i) {
			w = FindWindowExW(parent, w, kWakeWindowClass, nullptr);
			if (!w) {
				break;
			}
			if (PostMessageW(w, WM_CLOSE, 0, 0)) {
				++asked;
			}
		}
	}
	if (asked > 0) {
		blog(LOG_INFO, "[certifried-bridge] voice open: the listener was asked to quit");
	}
}

template<class T> void release(T *&p)
{
	if (p) {
		p->Release();
		p = nullptr;
	}
}

} // namespace

fs::path wakeJsonPath()
{
	PWSTR local = nullptr;
	fs::path file;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &local)) && local) {
		file = fs::path(local) / cf_wake_names::kDataFolder / cf_wake_names::kWakeJson;
	}
	CoTaskMemFree(local);
	return file;
}

bool wakeSwitchOn()
{
	return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kWakeRunValue, RRF_RT_ANY, nullptr, nullptr, nullptr) ==
	       ERROR_SUCCESS;
}

bool setWakeSwitch(bool on, const fs::path &appDir, bool *startsAtSignInOnly)
{
	if (startsAtSignInOnly) {
		*startsAtSignInOnly = false;
	}
	if (on) {
		if (appDir.empty()) {
			blog(LOG_WARNING, "[certifried-bridge] voice open: the app's folder is not known");
			return false;
		}
		const std::wstring data = wakeRunCommand(appDir);
		const LSTATUS st = RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kWakeRunValue, REG_SZ, data.c_str(),
						   static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)));
		if (st != ERROR_SUCCESS) {
			blog(LOG_WARNING,
			     "[certifried-bridge] voice open: the sign-in entry was not written (error %ld)", (long)st);
			return false;
		}
		blog(LOG_INFO, "[certifried-bridge] voice open: on (starts at sign-in)");
		const bool elevated = startListener(appDir);
		if (startsAtSignInOnly) {
			*startsAtSignInOnly = elevated;
		}
		return true;
	}
	const LSTATUS st = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kWakeRunValue);
	if (st != ERROR_SUCCESS && st != ERROR_FILE_NOT_FOUND) {
		blog(LOG_WARNING, "[certifried-bridge] voice open: the sign-in entry was not removed (error %ld)",
		     (long)st);
		return false;
	}
	blog(LOG_INFO, "[certifried-bridge] voice open: off");
	quitListener();
	return true;
}

std::string wakeEndpointName(const std::string &endpointId)
{
	// A thread that already has COM (the Qt thread: STA) answers RPC_E_CHANGED_MODE and keeps its own.
	const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	std::string name;
	IMMDeviceEnumerator *e = nullptr;
	IMMDevice *d = nullptr;
	IPropertyStore *props = nullptr;
	if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
				       reinterpret_cast<void **>(&e))) &&
	    e) {
		std::wstring wid;
		HRESULT hr = E_FAIL;
		if (endpointId.empty() || endpointId == kWakeDefaultEndpoint) {
			hr = e->GetDefaultAudioEndpoint(eCapture, eConsole, &d);
		} else if (endpointId == kWakeCommunicationsEndpoint) {
			// The device OBS opens for a mic source set to "Default", and the listener for "communications".
			hr = e->GetDefaultAudioEndpoint(eCapture, eCommunications, &d);
		} else if (toWide(endpointId, wid)) {
			hr = e->GetDevice(wid.c_str(), &d);
		}
		if (SUCCEEDED(hr) && d && SUCCEEDED(d->OpenPropertyStore(STGM_READ, &props)) && props) {
			PROPVARIANT v;
			PropVariantInit(&v);
			if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR &&
			    v.pwszVal) {
				name = toUtf8(v.pwszVal);
			}
			PropVariantClear(&v);
		}
	}
	release(props);
	release(d);
	release(e);
	if (SUCCEEDED(com)) {
		CoUninitialize();
	}
	return name;
}

} // namespace cf
