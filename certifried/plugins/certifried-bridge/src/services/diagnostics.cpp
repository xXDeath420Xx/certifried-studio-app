#include "services/diagnostics.hpp"

#include "services/scrub.hpp"
#include "services/zip-writer.hpp"

#include <QByteArray>

#include <nlohmann/json.hpp>

#include <bcrypt.h>
#include <dpapi.h>
#include <dxgi1_6.h>
#include <knownfolders.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <optional>
#include <set>

namespace cf {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

constexpr DWORD kMaxConfigFileBytes = 1024 * 1024;
constexpr size_t kMaxStudioSecrets = 256;
constexpr size_t kMaxProfiles = 64;
constexpr size_t kMaxDirEntries = 4096;
constexpr int kMaxNameTries = 100;

bool cancelled(const std::atomic<bool> *cancel)
{
	return cancel && cancel->load();
}

// The whole file when it is at most maxBytes, else its last maxBytes (with a note at the top). Shares read, write
// and delete, so a log OBS or the bridge is still writing can be read. ok=false when it cannot be read.
std::string readTail(const fs::path &file, size_t maxBytes, bool *ok = nullptr, bool note = true)
{
	if (ok) {
		*ok = false;
	}
	HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		return {};
	}
	LARGE_INTEGER size{};
	std::string out;
	if (GetFileSizeEx(h, &size) && size.QuadPart >= 0) {
		const uint64_t total = static_cast<uint64_t>(size.QuadPart);
		const uint64_t take = std::min<uint64_t>(total, maxBytes);
		LARGE_INTEGER at{};
		at.QuadPart = static_cast<LONGLONG>(total - take);
		if (SetFilePointerEx(h, at, nullptr, FILE_BEGIN)) {
			out.resize(static_cast<size_t>(take));
			DWORD got = 0;
			size_t done = 0;
			while (done < out.size() &&
			       ReadFile(h, out.data() + done,
					static_cast<DWORD>(std::min<size_t>(out.size() - done, 1 << 20)), &got,
					nullptr) &&
			       got > 0) {
				done += got;
			}
			out.resize(done);
			if (ok) {
				*ok = true;
			}
			if (note && total > take) {
				out = "[CertiFried: the first " + std::to_string(total - take) +
				      " bytes of this file were left out]\r\n" + out;
			}
		}
	}
	CloseHandle(h);
	return out;
}

std::optional<json> readJson(const fs::path &file)
{
	bool ok = false;
	const std::string text = readTail(file, kMaxConfigFileBytes + 1, &ok, false);
	if (!ok || text.size() > kMaxConfigFileBytes) {
		return std::nullopt;
	}
	json j = json::parse(text, nullptr, /*allow_exceptions=*/false);
	if (j.is_discarded()) {
		return std::nullopt;
	}
	return j;
}

std::string bytesOf(const QByteArray &b)
{
	return std::string(b.constData(), static_cast<size_t>(b.size()));
}

std::optional<std::string> dpapiOpen(const std::string &b64)
{
	QByteArray blob = QByteArray::fromBase64(QByteArray::fromStdString(b64));
	if (blob.isEmpty()) {
		return std::nullopt;
	}
	DATA_BLOB in{static_cast<DWORD>(blob.size()), reinterpret_cast<BYTE *>(blob.data())};
	DATA_BLOB out{};
	if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
		return std::nullopt;
	}
	std::string text(reinterpret_cast<const char *>(out.pbData), out.cbData);
	SecureZeroMemory(out.pbData, out.cbData);
	LocalFree(out.pbData);
	return text;
}

// Studio's local-key.js: base64(iv 12 | tag 16 | ciphertext), AES-256-GCM, no additional data.
std::optional<std::string> localOpen(const std::string &key, const std::string &b64)
{
	const std::string all = bytesOf(QByteArray::fromBase64(QByteArray::fromStdString(b64)));
	if (key.size() != 32 || all.size() < 28 || all.size() > 64 * 1024) {
		return std::nullopt;
	}
	BCRYPT_ALG_HANDLE alg = nullptr;
	if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) {
		return std::nullopt;
	}
	std::optional<std::string> result;
	BCRYPT_KEY_HANDLE k = nullptr;
	if (BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM, sizeof(BCRYPT_CHAIN_MODE_GCM),
			      0) == 0 &&
	    BCryptGenerateSymmetricKey(alg, &k, nullptr, 0, (PUCHAR)key.data(), 32, 0) == 0) {
		std::string iv = all.substr(0, 12), tag = all.substr(12, 16);
		const std::string ct = all.substr(28);
		BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
		BCRYPT_INIT_AUTH_MODE_INFO(info);
		info.pbNonce = reinterpret_cast<PUCHAR>(iv.data());
		info.cbNonce = 12;
		info.pbTag = reinterpret_cast<PUCHAR>(tag.data());
		info.cbTag = 16;
		std::string plain(ct.size(), '\0');
		ULONG got = 0;
		if (BCryptDecrypt(k, (PUCHAR)ct.data(), static_cast<ULONG>(ct.size()), &info, nullptr, 0,
				  reinterpret_cast<PUCHAR>(plain.data()), static_cast<ULONG>(plain.size()), &got,
				  0) == 0) {
			plain.resize(got);
			result = plain;
		}
		SecureZeroMemory(plain.data(), plain.size());
		BCryptDestroyKey(k);
	}
	BCryptCloseAlgorithmProvider(alg, 0);
	return result;
}

std::vector<fs::path> newestFiles(const fs::path &dir, bool (*match)(const std::wstring &), size_t n)
{
	std::vector<fs::path> files;
	std::error_code ec;
	size_t seen = 0;
	for (fs::directory_iterator it(dir, ec), end; !ec && it != end && seen < kMaxDirEntries;
	     it.increment(ec), ++seen) {
		std::error_code fec;
		if (it->is_regular_file(fec) && match(it->path().filename().wstring())) {
			files.push_back(it->path());
		}
	}
	// The names start with the date: name order is age order.
	std::sort(files.begin(), files.end(),
		  [](const fs::path &a, const fs::path &b) { return a.filename().wstring() > b.filename().wstring(); });
	if (files.size() > n) {
		files.resize(n);
	}
	return files;
}

bool digitsAt(const std::wstring &s, size_t at, size_t count)
{
	if (at + count > s.size()) {
		return false;
	}
	for (size_t i = at; i < at + count; ++i) {
		if (s[i] < L'0' || s[i] > L'9') {
			return false;
		}
	}
	return true;
}

// "YYYY-MM-DD HH-MM-SS" at s[at].
bool stampAt(const std::wstring &s, size_t at)
{
	return s.size() >= at + 19 && digitsAt(s, at, 4) && s[at + 4] == L'-' && digitsAt(s, at + 5, 2) &&
	       s[at + 7] == L'-' && digitsAt(s, at + 8, 2) && s[at + 10] == L' ' && digitsAt(s, at + 11, 2) &&
	       s[at + 13] == L'-' && digitsAt(s, at + 14, 2) && s[at + 16] == L'-' && digitsAt(s, at + 17, 2);
}

bool isObsLog(const std::wstring &n)
{
	return n.size() == 23 && stampAt(n, 0) && n.compare(19, 4, L".txt") == 0;
}

bool isEngineLog(const std::wstring &n)
{
	// studio-engine-YYYY-MM-DD.log
	return n.size() == 28 && n.rfind(L"studio-engine-", 0) == 0 && digitsAt(n, 14, 4) && n[18] == L'-' &&
	       digitsAt(n, 19, 2) && n[21] == L'-' && digitsAt(n, 22, 2) && n.compare(24, 4, L".log") == 0;
}

bool isCrashLog(const std::wstring &n)
{
	return n.size() == 29 && n.rfind(L"Crash ", 0) == 0 && stampAt(n, 6) && n.compare(25, 4, L".txt") == 0;
}

std::string narrow(const std::wstring &w)
{
	if (w.empty()) {
		return {};
	}
	const int n =
		WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
	std::string out(static_cast<size_t>(std::max(n, 0)), '\0');
	if (n > 0) {
		WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
	}
	return out;
}

std::string regString(HKEY root, const wchar_t *key, const wchar_t *value)
{
	wchar_t buf[512] = {};
	DWORD size = sizeof(buf) - sizeof(wchar_t);
	if (RegGetValueW(root, key, value, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, buf, &size) !=
	    ERROR_SUCCESS) {
		return {};
	}
	return narrow(buf);
}

DWORD regDword(HKEY root, const wchar_t *key, const wchar_t *value)
{
	DWORD v = 0, size = sizeof(v);
	return RegGetValueW(root, key, value, RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, nullptr, &v, &size) ==
			       ERROR_SUCCESS
		       ? v
		       : 0;
}

std::string systemText(const DiagnosticsInput &in)
{
	std::string t = "CertiFried Studio " + in.appVersion + "\r\n";
	t += std::string("Install: ") + (in.portable ? "portable" : (in.allUsersInstall ? "all users" : "this user")) +
	     "\r\n";
	t += std::string("Running as administrator: ") + (in.elevated ? "yes" : "no") + "\r\n\r\n";

	// Windows: RtlGetVersion (GetVersionEx lies to programs without a manifest entry) and the registry's names.
	using RtlGetVersionFn = LONG(WINAPI *)(PRTL_OSVERSIONINFOW);
	RTL_OSVERSIONINFOW v{};
	v.dwOSVersionInfoSize = sizeof(v);
	if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
		if (auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"))) {
			fn(&v);
		}
	}
	const wchar_t *cv = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
	t += "Windows: " + regString(HKEY_LOCAL_MACHINE, cv, L"ProductName") + " " +
	     regString(HKEY_LOCAL_MACHINE, cv, L"DisplayVersion") + " (" + std::to_string(v.dwMajorVersion) + "." +
	     std::to_string(v.dwMinorVersion) + " build " + std::to_string(v.dwBuildNumber) + "." +
	     std::to_string(regDword(HKEY_LOCAL_MACHINE, cv, L"UBR")) + ")\r\n";
	t += "CPU: " +
	     regString(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
		       L"ProcessorNameString") +
	     " (" + std::to_string(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)) + " logical processors)\r\n";
	MEMORYSTATUSEX mem{};
	mem.dwLength = sizeof(mem);
	if (GlobalMemoryStatusEx(&mem)) {
		t += "RAM: " + std::to_string(mem.ullTotalPhys / (1024 * 1024)) + " MB\r\n";
	}

	// Graphics cards and their drivers (DXGI; the driver version is the user-mode driver's).
	t += "\r\nGraphics:\r\n";
	IDXGIFactory1 *factory = nullptr;
	if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory)))) {
		IDXGIAdapter1 *adapter = nullptr;
		for (UINT i = 0; i < 16 && factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
			DXGI_ADAPTER_DESC1 d{};
			if (SUCCEEDED(adapter->GetDesc1(&d))) {
				char ids[64];
				std::snprintf(ids, sizeof(ids), "vendor %04X device %04X", d.VendorId, d.DeviceId);
				std::string line = "  " + narrow(d.Description) + " (" + ids + ", " +
						   std::to_string(d.DedicatedVideoMemory / (1024 * 1024)) + " MB";
				LARGE_INTEGER umd{};
				if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd))) {
					const uint64_t q = static_cast<uint64_t>(umd.QuadPart);
					line += ", driver " + std::to_string((q >> 48) & 0xFFFF) + "." +
						std::to_string((q >> 32) & 0xFFFF) + "." +
						std::to_string((q >> 16) & 0xFFFF) + "." + std::to_string(q & 0xFFFF);
				}
				if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
					line += ", software";
				}
				t += line + ")\r\n";
			}
			adapter->Release();
		}
		factory->Release();
	}
	return t;
}

const char *kReadme =
	"CertiFried Studio diagnostics\r\n"
	"=============================\r\n"
	"\r\n"
	"This file was made on this PC by Help > Create diagnostics file. Nothing was sent anywhere: you decide whether\r\n"
	"to give it to someone.\r\n"
	"\r\n"
	"Inside: the newest 3 OBS logs (logs/obs), the newest 3 Studio engine logs (logs/studio-engine), the newest 3 crash\r\n"
	"reports (crashes), the performance guard's facts, findings and stats (performance-guard.*), the loaded modules and\r\n"
	"the OBS version each was built for (modules.txt), the Windows version, CPU, RAM, graphics cards and drivers\r\n"
	"(system.txt), and Veyra's state (veyra.txt) with the end of its headless log (logs/veyra).\r\n"
	"\r\n"
	"Removed from every file: the obs-websocket password, Studio's session token and saved secrets, stream keys,\r\n"
	"passwords and tokens (also inside web addresses and settings), your privacy-guard words, and your Windows user\r\n"
	"folder (shown as %USERPROFILE%). Please look through the files before you share them.\r\n";

} // namespace

std::vector<std::string> readStudioSecrets(const fs::path &studioDir)
{
	std::vector<std::string> out;
	const auto j = readJson(studioDir / "secrets.json");
	if (!j || !j->is_object()) {
		return out;
	}
	bool ok = false;
	std::string key = readTail(studioDir / "local-key.bin", 33, &ok, false);
	if (!ok || key.size() != 32) {
		SecureZeroMemory(key.data(), key.size());
		key.clear();
	}
	for (auto it = j->begin(); it != j->end() && out.size() < kMaxStudioSecrets; ++it) {
		const json &v = it.value();
		std::optional<std::string> plain;
		if (v.is_string()) {
			plain = dpapiOpen(v.get<std::string>()); // 0.2.0's untagged form
		} else if (v.is_object()) {
			const auto ver = v.find("v");
			const auto scheme = v.find("scheme");
			const auto data = v.find("data");
			if (ver != v.end() && ver->is_number_integer() && ver->get<int>() == 2 && scheme != v.end() &&
			    scheme->is_string() && data != v.end() && data->is_string()) {
				const std::string s = scheme->get<std::string>();
				if (s == "dpapi") {
					plain = dpapiOpen(data->get<std::string>());
				} else if (s == "local" && !key.empty()) {
					plain = localOpen(key, data->get<std::string>());
				}
			}
		}
		if (plain && !plain->empty() && plain->size() <= kMaxSecretLength) {
			out.push_back(std::move(*plain));
		}
		if (plain) {
			SecureZeroMemory(plain->data(), plain->size());
		}
	}
	SecureZeroMemory(key.data(), key.size());
	return out;
}

std::vector<std::string> readPrivacyWords(const fs::path &studioDir)
{
	std::vector<std::string> out;
	const auto j = readJson(studioDir / "settings.json");
	if (!j || !j->is_object()) {
		return out;
	}
	const auto tools = j->find("tools");
	if (tools == j->end() || !tools->is_object()) {
		return out;
	}
	const auto privacy = tools->find("privacy");
	if (privacy == tools->end() || !privacy->is_object()) {
		return out;
	}
	const auto words = privacy->find("words");
	if (words == privacy->end() || !words->is_array()) {
		return out;
	}
	for (const json &w : *words) {
		if (out.size() >= kMaxPrivacyWords) {
			break;
		}
		if (w.is_string() && !w.get<std::string>().empty() &&
		    w.get<std::string>().size() <= kMaxPrivacyWordBytes) {
			out.push_back(w.get<std::string>());
		}
	}
	return out;
}

std::vector<std::string> readConfigSecrets(const fs::path &configRoot)
{
	std::vector<std::string> out;
	auto take = [&](const json &obj, const char *name) {
		const auto it = obj.find(name);
		if (it != obj.end() && it->is_string() && !it->get<std::string>().empty() &&
		    it->get<std::string>().size() <= kMaxSecretLength) {
			out.push_back(it->get<std::string>());
		}
	};
	if (const auto ws = readJson(configRoot / "plugin_config" / "obs-websocket" / "config.json");
	    ws && ws->is_object()) {
		take(*ws, "server_password");
	}
	std::error_code ec;
	size_t seen = 0;
	for (fs::directory_iterator it(configRoot / "basic" / "profiles", ec), end;
	     !ec && it != end && seen < kMaxProfiles; it.increment(ec), ++seen) {
		std::error_code dec;
		if (!it->is_directory(dec)) {
			continue;
		}
		const auto service = readJson(it->path() / "service.json");
		if (!service || !service->is_object()) {
			continue;
		}
		const auto settings = service->find("settings");
		if (settings != service->end() && settings->is_object()) {
			for (const char *name : {"key", "password", "bearer_token"}) {
				take(*settings, name);
			}
		}
	}
	return out;
}

void wipeSecrets(std::vector<std::string> &secrets)
{
	for (std::string &s : secrets) {
		SecureZeroMemory(s.data(), s.size());
		s.clear();
		s.shrink_to_fit();
	}
	secrets.clear();
}

fs::path desktopFolder()
{
	PWSTR raw = nullptr;
	fs::path out;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_DEFAULT, nullptr, &raw)) && raw) {
		out = raw;
	}
	CoTaskMemFree(raw);
	return out;
}

std::wstring diagnosticsFileName(const SYSTEMTIME &t, int n)
{
	wchar_t buf[96];
	std::swprintf(buf, 96, L"CertiFried Studio diagnostics %04u-%02u-%02u %02u-%02u-%02u", t.wYear, t.wMonth,
		      t.wDay, t.wHour, t.wMinute, t.wSecond);
	std::wstring name = buf;
	if (n > 1) {
		name += L" (" + std::to_wstring(n) + L")";
	}
	return name + L".zip";
}

DiagnosticsResult createDiagnostics(const DiagnosticsInput &in, const std::atomic<bool> *cancel)
{
	DiagnosticsResult r;
	std::error_code ec;
	if (in.outDir.empty() || !fs::is_directory(in.outDir, ec)) {
		r.error = "The Desktop folder could not be found, so no diagnostics file was made.";
		return r;
	}
	if (cancelled(cancel)) {
		r.error = "Cancelled.";
		return r;
	}

	// The values to remove: decrypted only here, wiped before returning.
	std::vector<std::string> secrets = readStudioSecrets(in.configRoot / "studio");
	for (std::string &s : readConfigSecrets(in.configRoot)) {
		secrets.push_back(std::move(s));
	}
	for (const std::string &s : in.extraSecrets) {
		secrets.push_back(s);
	}
	const std::vector<std::string> words = readPrivacyWords(in.configRoot / "studio");
	const std::string profile = narrow(in.profileDir);
	auto clean = [&](const std::string &text) {
		return scrubProfilePath(scrub(text, secrets, words), profile);
	};

	// The file: a new name each time, never an existing file.
	SYSTEMTIME now{};
	GetLocalTime(&now);
	HANDLE file = INVALID_HANDLE_VALUE;
	fs::path path;
	for (int n = 1; n <= kMaxNameTries && file == INVALID_HANDLE_VALUE; ++n) {
		path = in.outDir / diagnosticsFileName(now, n);
		file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS) {
			break;
		}
	}
	if (file == INVALID_HANDLE_VALUE) {
		wipeSecrets(secrets);
		r.error = "The diagnostics file could not be created on the Desktop (error " +
			  std::to_string(GetLastError()) + ").";
		return r;
	}

	ZipWriter zip(
		[file](const char *data, size_t size) {
			while (size > 0) {
				DWORD wrote = 0;
				const DWORD chunk = static_cast<DWORD>(std::min<size_t>(size, 1 << 20));
				if (!WriteFile(file, data, chunk, &wrote, nullptr) || wrote == 0) {
					return false;
				}
				data += wrote;
				size -= wrote;
			}
			return true;
		},
		dosTime(now.wHour, now.wMinute, now.wSecond), dosDate(now.wYear, now.wMonth, now.wDay));

	bool ok = true;
	auto add = [&](const std::string &name, const std::string &text) {
		if (!ok || cancelled(cancel)) {
			ok = false;
			return;
		}
		ok = zip.add(name, clean(text));
		if (ok) {
			r.entries.push_back(name);
		}
	};
	auto addFiles = [&](const std::string &folder, const std::vector<fs::path> &files) {
		for (const fs::path &f : files) {
			bool read = false;
			const std::string text = readTail(f, kMaxDiagnosticsFileBytes, &read);
			if (read) {
				add(folder + narrow(f.filename().wstring()), text);
			}
		}
	};

	add("README.txt", kReadme);
	add("system.txt", systemText(in));
	add("modules.txt", in.moduleList.empty() ? std::string("(no module list)\r\n") : in.moduleList);
	add("performance-guard.json", in.guardJson.empty() ? std::string("{}") : in.guardJson);

	const fs::path logs = in.configRoot / "logs";
	const std::vector<fs::path> obsLogs = newestFiles(logs, isObsLog, kDiagnosticsLogsEach);
	{
		std::string guardLines;
		if (!obsLogs.empty()) {
			const std::string newest = readTail(obsLogs.front(), kMaxDiagnosticsFileBytes);
			size_t at = 0;
			while (at < newest.size()) {
				size_t end = newest.find('\n', at);
				if (end == std::string::npos) {
					end = newest.size();
				}
				const std::string line = newest.substr(at, end - at + (end < newest.size() ? 1 : 0));
				if (line.find("[performance-guard]") != std::string::npos) {
					guardLines += line;
				}
				at = end + 1;
			}
		}
		add("performance-guard.txt",
		    guardLines.empty() ? std::string("(no [performance-guard] lines)\r\n") : guardLines);
	}
	addFiles("logs/obs/", obsLogs);
	addFiles("logs/studio-engine/", newestFiles(logs, isEngineLog, kDiagnosticsLogsEach));
	addFiles("crashes/", newestFiles(in.configRoot / "crashes", isCrashLog, kDiagnosticsLogsEach));

	// Final review m5: Veyra's side, so nobody has to send headless.log by hand.
	{
		bool read = false;
		const std::string veyraLog =
			in.veyraLog.empty() ? std::string() : readTail(in.veyraLog, kMaxDiagnosticsVeyraLogBytes, &read);
		std::string text = "Veyra (headless), as the app's bridge sees it: " +
				   (in.veyraState.empty() ? std::string("not available") : in.veyraState) + "\r\n";
		text += "headless.log: " +
			(in.veyraLog.empty() ? std::string("no Veyra install found")
					     : narrow(in.veyraLog.wstring()) + (read ? "" : " (not found or not readable)")) +
			"\r\n";
		add("veyra.txt", text);
		if (read) {
			add("logs/veyra/headless.log", veyraLog);
		}
	}

	ok = ok && zip.finish();
	ok = FlushFileBuffers(file) && ok;
	CloseHandle(file);
	wipeSecrets(secrets);
	if (!ok) {
		// Only the file this run created (CREATE_NEW above).
		DeleteFileW(path.c_str());
		r.entries.clear();
		r.error = cancelled(cancel) ? "Cancelled." : "The diagnostics file could not be written completely.";
		return r;
	}
	r.ok = true;
	r.file = path;
	return r;
}

} // namespace cf
