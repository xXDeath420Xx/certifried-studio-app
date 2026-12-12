// certifried/shared/app-exclusion.hpp (Task 2.11, rule M01) with real Windows objects: the app's mutex is owned by
// this user and opens for SYNCHRONIZE only (what Electron Studio 0.2.32's isHeld asks for); a mutex that exists but
// denies us (an elevated Electron Studio's default DACL) counts as present; processes are found by image name and
// session without a process handle.
//
// Not covered here: a mutex made by an elevated process and opened by an unelevated one (CI cannot run an elevated
// holder). The DACL checked below is what makes that work: it names this user's SID, which elevated and unelevated
// tokens share, and grants SYNCHRONIZE, which a High integrity label does not block (it is not a write right).
#include "check.hpp"
#include "../../../shared/app-exclusion.hpp"

#include <aclapi.h>

#include <string>

namespace {

std::wstring uniqueName(const wchar_t *tag)
{
	return std::wstring(L"Local\\cf-test-") + tag + L"-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
	       std::to_wstring(GetTickCount64());
}

std::wstring sidText(PSID sid)
{
	wchar_t *text = nullptr;
	std::wstring out;
	if (sid && ConvertSidToStringSidW(sid, &text)) {
		out = text;
		LocalFree(text);
	}
	return out;
}

std::wstring ownImageName()
{
	wchar_t path[MAX_PATH];
	const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
	std::wstring p(path, n);
	return p.substr(p.find_last_of(L"\\/") + 1);
}

} // namespace

int main()
{
	// The SDDL: owner this user, protected DACL, SYNCHRONIZE for this user only.
	CHECK(cf_exclusion::appMutexSddl(L"S-1-5-21-1-2-3-1001") ==
	      L"O:S-1-5-21-1-2-3-1001D:P(A;;0x00100000;;;S-1-5-21-1-2-3-1001)");
	const std::wstring me = cf_exclusion::currentUserSid();
	CHECK(me.rfind(L"S-1-", 0) == 0);

	// The app's mutex: made with that descriptor.
	{
		const std::wstring name = uniqueName(L"app");
		CHECK(!cf_exclusion::mutexPresent(name.c_str()));
		DWORD error = 1;
		HANDLE h = cf_exclusion::createAppMutex(name.c_str(), &error);
		CHECK(h != nullptr && error == ERROR_SUCCESS);

		// Our handle has SYNCHRONIZE only; the owner may always read the descriptor (READ_CONTROL).
		HANDLE rc = OpenMutexW(READ_CONTROL, FALSE, name.c_str());
		CHECK(rc != nullptr);
		PSID owner = nullptr;
		PACL dacl = nullptr;
		PSECURITY_DESCRIPTOR sd = nullptr;
		CHECK(rc && GetSecurityInfo(rc, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner,
				      nullptr, &dacl, nullptr, &sd) == ERROR_SUCCESS);
		CHECK(sidText(owner) == me);
		CHECK(dacl && dacl->AceCount == 1);
		if (dacl && dacl->AceCount == 1) {
			void *ace = nullptr;
			CHECK(GetAce(dacl, 0, &ace));
			auto *allowed = static_cast<ACCESS_ALLOWED_ACE *>(ace);
			CHECK(allowed->Header.AceType == ACCESS_ALLOWED_ACE_TYPE);
			CHECK(allowed->Mask == SYNCHRONIZE);
			CHECK(sidText(reinterpret_cast<PSID>(&allowed->SidStart)) == me);
		}
		if (sd) {
			LocalFree(sd);
		}
		if (rc) {
			CloseHandle(rc);
		}

		// What Electron Studio asks for opens; anything more is refused.
		HANDLE sync = OpenMutexW(SYNCHRONIZE, FALSE, name.c_str());
		CHECK(sync != nullptr);
		if (sync) {
			CloseHandle(sync);
		}
		HANDLE all = OpenMutexW(MUTEX_ALL_ACCESS, FALSE, name.c_str());
		CHECK(all == nullptr && GetLastError() == ERROR_ACCESS_DENIED);
		CHECK(cf_exclusion::mutexPresent(name.c_str()));

		// A second copy of the app opens the same mutex (SYNCHRONIZE only).
		DWORD error2 = 1;
		HANDLE h2 = cf_exclusion::createAppMutex(name.c_str(), &error2);
		CHECK(h2 != nullptr && error2 == ERROR_SUCCESS);
		if (h2) {
			CloseHandle(h2);
		}
		CloseHandle(h);
		CHECK(!cf_exclusion::mutexPresent(name.c_str()));
	}

	// A mutex that exists but denies us (an empty protected DACL; an elevated Electron Studio's default DACL denies an
	// unelevated app the same way): present.
	{
		const std::wstring name = uniqueName(L"denied");
		PSECURITY_DESCRIPTOR sd = nullptr;
		CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P", SDDL_REVISION_1, &sd, nullptr));
		SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
		HANDLE h = CreateMutexExW(&sa, name.c_str(), 0, SYNCHRONIZE);
		CHECK(h != nullptr);
		HANDLE probe = OpenMutexW(SYNCHRONIZE, FALSE, name.c_str());
		CHECK(probe == nullptr && GetLastError() == ERROR_ACCESS_DENIED);
		CHECK(cf_exclusion::mutexPresent(name.c_str()));
		if (h) {
			CloseHandle(h);
		}
		if (sd) {
			LocalFree(sd);
		}
	}

	// Processes by exact image name (any case) in this session, with no process handle.
	{
		const DWORD session = cf_exclusion::currentSession();
		CHECK(session != 0xFFFFFFFF);
		std::wstring own = ownImageName();
		CHECK(cf_exclusion::processInSession(own.c_str(), session));
		for (auto &c : own) {
			c = static_cast<wchar_t>(towupper(c));
		}
		CHECK(cf_exclusion::processInSession(own.c_str(), session));
		CHECK(!cf_exclusion::processInSession(own.c_str(), session + 1000));
		CHECK(!cf_exclusion::processInSession(L"cf-no-such-image-4f1c.exe", session));
		CHECK(!cf_exclusion::processInSession((own.substr(0, own.size() - 4)).c_str(), session)); // no ".exe"
	}

	return CHECK_RESULT();
}
