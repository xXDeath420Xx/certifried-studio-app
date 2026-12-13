#include "updater/electron-retire.hpp"

#include "services/win-text.hpp"
#include "updater/detached-start.hpp"
#include "updater/retire-rules.hpp"

#include "app-exclusion.hpp"

#include <obs-module.h>

#include <QString>
#include <QStringList>

#include <filesystem>
#include <vector>

namespace cf {

namespace {

namespace fs = std::filesystem;

// Electron Studio's per-user uninstall entry (as services/link-pipe.cpp reads it for the link registration).
constexpr wchar_t kElectronUninstallKey[] =
	L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\941b546e-d3e3-5c37-8fea-e68245ddaa46";

// A REG_SZ value of HKCU\<subkey>, at most 4 KB; "" when missing, too long or not a string.
std::wstring readUserString(const wchar_t *subkey, const wchar_t *value)
{
	DWORD bytes = 0;
	if (RegGetValueW(HKEY_CURRENT_USER, subkey, value, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
	    bytes == 0 || bytes > 4096) {
		return std::wstring();
	}
	std::vector<wchar_t> buf(bytes / sizeof(wchar_t) + 1, L'\0');
	DWORD size = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
	if (RegGetValueW(HKEY_CURRENT_USER, subkey, value, RRF_RT_REG_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS) {
		return std::wstring();
	}
	buf.back() = L'\0';
	return std::wstring(buf.data());
}

} // namespace

std::wstring findElectronUninstaller()
{
	const std::string name = toUtf8(readUserString(kElectronUninstallKey, L"DisplayName"));
	if (!isElectronStudioDisplayName(name)) {
		return std::wstring();
	}
	const std::string path = electronUninstallerPath(toUtf8(readUserString(kElectronUninstallKey, L"UninstallString")));
	std::wstring wide;
	if (path.empty() || !toWide(path, wide) || wide.empty()) {
		return std::wstring();
	}
	std::error_code ec;
	if (!fs::is_regular_file(fs::path(wide), ec)) {
		return std::wstring();
	}
	return wide;
}

RetireStart startElectronUninstall()
{
	if (cf_exclusion::electronStudioRunning()) {
		blog(LOG_INFO, "[certifried-bridge] older CertiFried Studio: not removed, it is running");
		return RetireStart::Running;
	}
	const std::wstring uninstaller = findElectronUninstaller();
	if (uninstaller.empty()) {
		blog(LOG_INFO, "[certifried-bridge] older CertiFried Studio: no uninstaller found, nothing removed");
		return RetireStart::NotInstalled;
	}
	QStringList args;
	for (const std::string &a : electronUninstallArguments()) {
		args << QString::fromStdString(a);
	}
	const QString program = QString::fromStdWString(uninstaller);
	const QString dir = QString::fromStdWString(fs::path(uninstaller).parent_path().wstring());
	qint64 pid = -1;
	if (!startDetachedNoInherit(program, args, dir, &pid)) {
		blog(LOG_WARNING, "[certifried-bridge] older CertiFried Studio: its uninstaller could not be started: %s",
		     toUtf8(uninstaller).c_str());
		return RetireStart::Failed;
	}
	blog(LOG_INFO, "[certifried-bridge] older CertiFried Studio: its uninstaller runs (pid %lld): %s /currentuser /S",
	     static_cast<long long>(pid), toUtf8(uninstaller).c_str());
	return RetireStart::Started;
}

} // namespace cf
