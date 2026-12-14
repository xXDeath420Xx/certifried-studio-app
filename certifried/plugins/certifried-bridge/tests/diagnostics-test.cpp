// Task 3.4: the diagnostics file end to end, on a made-up config folder in %TEMP% (never a real one): Studio's
// secrets.json values (DPAPI, untagged DPAPI, and the local AES-GCM key scheme, all sealed here with random values), the
// privacy words of Studio's settings, the obs-websocket password, a profile's stream key, and the engine token are
// planted in the logs and crash reports; the zip must hold the expected files and none of those values, keep
// unrelated text, and never overwrite an existing file. Values are never printed.

#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>

#include <QByteArray>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "services/diagnostics.hpp"

#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace fs = std::filesystem;

static std::string randomToken(size_t n)
{
	static const char *alphabet = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
	std::vector<unsigned char> bytes(n);
	BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	std::string out;
	for (unsigned char b : bytes) {
		out += alphabet[b % 62];
	}
	return out;
}

static void writeFile(const fs::path &p, const std::string &content)
{
	fs::create_directories(p.parent_path());
	std::ofstream out(p, std::ios::binary | std::ios::trunc);
	out << content;
}

static std::string readFile(const fs::path &p)
{
	std::ifstream in(p, std::ios::binary);
	return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

static std::string dpapiSeal(const std::string &text)
{
	DATA_BLOB in{static_cast<DWORD>(text.size()), reinterpret_cast<BYTE *>(const_cast<char *>(text.data()))};
	DATA_BLOB out{};
	if (!CryptProtectData(&in, L"", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
		return {};
	}
	const QByteArray b64 =
		QByteArray(reinterpret_cast<const char *>(out.pbData), static_cast<int>(out.cbData)).toBase64();
	LocalFree(out.pbData);
	return b64.toStdString();
}

// Studio's local-key.js sealLocal: base64(iv 12 | tag 16 | ciphertext), AES-256-GCM, no AAD.
static std::string localSeal(const std::string &key, const std::string &text)
{
	BCRYPT_ALG_HANDLE alg = nullptr;
	BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0);
	BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM, sizeof(BCRYPT_CHAIN_MODE_GCM), 0);
	BCRYPT_KEY_HANDLE k = nullptr;
	BCryptGenerateSymmetricKey(alg, &k, nullptr, 0, (PUCHAR)key.data(), 32, 0);
	unsigned char iv[12], tag[16];
	BCryptGenRandom(nullptr, iv, 12, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
	BCRYPT_INIT_AUTH_MODE_INFO(info);
	info.pbNonce = iv;
	info.cbNonce = 12;
	info.pbTag = tag;
	info.cbTag = 16;
	std::string ct(text.size(), '\0');
	ULONG got = 0;
	BCryptEncrypt(k, (PUCHAR)text.data(), static_cast<ULONG>(text.size()), &info, nullptr, 0, (PUCHAR)ct.data(),
		      static_cast<ULONG>(ct.size()), &got, 0);
	BCryptDestroyKey(k);
	BCryptCloseAlgorithmProvider(alg, 0);
	std::string all(reinterpret_cast<char *>(iv), 12);
	all.append(reinterpret_cast<char *>(tag), 16);
	all += ct;
	return QByteArray(all.data(), static_cast<int>(all.size())).toBase64().toStdString();
}

static bool has(const std::vector<std::string> &v, const std::string &s)
{
	for (const auto &x : v) {
		if (x == s) {
			return true;
		}
	}
	return false;
}

int main()
{
	wchar_t tmp[MAX_PATH] = {};
	GetTempPathW(MAX_PATH, tmp);
	const fs::path base = fs::path(tmp) / (L"cf-diag-test-" + std::to_wstring(GetCurrentProcessId()));
	std::error_code ec;
	fs::remove_all(base, ec);
	const fs::path root = base / L"certifried-studio-app";
	const fs::path out = base / L"Desktop";
	fs::create_directories(out);

	// Made-up secrets.
	const std::string dpapiSecret = randomToken(24);
	const std::string untaggedSecret = randomToken(30);
	const std::string localSecret = randomToken(20);
	const std::string wsPassword = randomToken(32);
	const std::string streamKey = "live_" + std::to_string(123456789) + "_" + randomToken(30);
	const std::string servicePassword = randomToken(18);
	const std::string engineToken = randomToken(64);
	const std::string privateWord = "Zorbleflax" + randomToken(4);
	const std::string privatePhrase = "Kensington Arms";

	const std::string localKey = randomToken(32); // 32 bytes
	writeFile(root / "studio" / "local-key.bin", localKey);
	writeFile(root / "studio" / "secrets.json",
		  "{\"obsPassword\":{\"v\":2,\"scheme\":\"dpapi\",\"data\":\"" + dpapiSeal(dpapiSecret) +
			  "\"},\"deviceToken\":\"" + dpapiSeal(untaggedSecret) +
			  "\",\"dev:hue:1\":{\"v\":2,\"scheme\":\"local\",\"data\":\"" +
			  localSeal(localKey, localSecret) +
			  "\"},\"junk\":{\"v\":2,\"scheme\":\"dpapi\",\"data\":\"!!notbase64!!\"},\"n\":5}");
	writeFile(root / "studio" / "settings.json", "{\"tools\":{\"privacy\":{\"enabled\":true,\"words\":[\"" +
							     privateWord + "\",\"" + privatePhrase + "\",7,null]}}}");
	writeFile(root / "plugin_config" / "obs-websocket" / "config.json",
		  "{\"server_enabled\":true,\"server_password\":\"" + wsPassword + "\"}");
	writeFile(root / "basic" / "profiles" / "Main" / "service.json",
		  "{\"type\":\"rtmp_common\",\"settings\":{\"service\":\"Twitch\",\"key\":\"" + streamKey +
			  "\",\"password\":\"" + servicePassword + "\"}}");

	// The sources: each read on its own first.
	const auto studio = cf::readStudioSecrets(root / "studio");
	CHECK(has(studio, dpapiSecret));
	CHECK(has(studio, untaggedSecret));
	CHECK(has(studio, localSecret));
	CHECK(studio.size() == 3);
	const auto words = cf::readPrivacyWords(root / "studio");
	CHECK(words.size() == 2 && has(words, privateWord) && has(words, privatePhrase));
	const auto config = cf::readConfigSecrets(root);
	CHECK(has(config, wsPassword) && has(config, streamKey) && has(config, servicePassword));
	// Missing or broken files: empty lists, no crash.
	CHECK(cf::readStudioSecrets(base / "nope").empty());
	CHECK(cf::readPrivacyWords(base / "nope").empty());
	writeFile(base / "broken" / "secrets.json", "{not json");
	CHECK(cf::readStudioSecrets(base / "broken").empty());
	// A local secret with the wrong key (another PC) cannot be opened: skipped.
	writeFile(base / "wrongkey" / "local-key.bin", randomToken(32));
	writeFile(base / "wrongkey" / "secrets.json",
		  "{\"a\":{\"v\":2,\"scheme\":\"local\",\"data\":\"" + localSeal(localKey, localSecret) + "\"}}");
	CHECK(cf::readStudioSecrets(base / "wrongkey").empty());

	// Logs that leak everything (as a misbehaving plugin might), plus text that must stay.
	const std::string leak = "ws " + wsPassword + " key=" + streamKey + " pw " + servicePassword + " token " +
				 engineToken + "\r\ndpapi " + dpapiSecret + " untagged " + untaggedSecret + " local " +
				 localSecret + "\r\nprivate " + privateWord + " at the " + privatePhrase + ".\r\n" +
				 "path " + "C:\\Users\\testuser\\AppData\\x\r\n" +
				 "10:00:00.000: [performance-guard] facts gpu \"Test GPU\" keep-this-line\r\n";
	for (const char *name : {"2026-12-01 10-00-00.txt", "2026-12-02 10-00-00.txt", "2026-12-03 10-00-00.txt",
				 "2026-12-04 10-00-00.txt", "2026-12-05 10-00-00.txt"}) {
		writeFile(root / "logs" / name, std::string("log ") + name + "\r\n" + leak);
	}
	for (const char *name : {"studio-engine-2026-12-01.log", "studio-engine-2026-12-02.log",
				 "studio-engine-2026-12-03.log", "studio-engine-2026-12-04.log"}) {
		writeFile(root / "logs" / name, std::string("engine ") + name + "\r\n" + leak);
	}
	for (const char *name : {"Crash 2026-12-01 10-00-00.txt", "Crash 2026-12-02 10-00-00.txt",
				 "Crash 2026-12-03 10-00-00.txt", "Crash 2026-12-04 10-00-00.txt"}) {
		writeFile(root / "crashes" / name, std::string("Unhandled exception: c0000005\r\n") + leak);
	}

	cf::DiagnosticsInput in;
	in.configRoot = root;
	in.outDir = out;
	in.appVersion = "33.0.3-cf.96";
	in.moduleList = "certifried-bridge.dll | CertiFried bridge | OBS 33.0.3 | shipped with the app\r\n";
	in.guardJson = "{\"facts\":null,\"findings\":[]}";
	in.extraSecrets = {engineToken};
	in.profileDir = L"C:\\Users\\testuser";
	// Final review m5: Veyra's state and the end of its headless.log (a log bigger than the cap: its start is cut).
	const std::string veyraToken = randomToken(64);
	in.extraSecrets.push_back(veyraToken);
	in.veyraState = "{\"state\":\"ready\",\"install\":{\"found\":true,\"nvidia\":true,\"amd\":false,\"intel\":false}}";
	in.veyraLog = base / "Veyra" / "runtime_local" / "user-data-2.0.0" / "headless.log";
	writeFile(in.veyraLog, "VEYRA-LOG-START" + std::string(cf::kMaxDiagnosticsVeyraLogBytes, 'v') + "\r\n" +
				       "token " + veyraToken + " key=" + streamKey + "\r\nVEYRA-LOG-END keep\r\n");

	const cf::DiagnosticsResult r = cf::createDiagnostics(in);
	CHECK(r.ok);
	CHECK(r.file.parent_path() == out);
	const std::wstring fname = r.file.filename().wstring();
	CHECK(fname.rfind(L"CertiFried Studio diagnostics ", 0) == 0 && fname.size() > 4 &&
	      fname.compare(fname.size() - 4, 4, L".zip") == 0);
	for (const char *e :
	     {"README.txt", "system.txt", "modules.txt", "performance-guard.json", "performance-guard.txt",
	      "logs/obs/2026-12-05 10-00-00.txt", "logs/obs/2026-12-04 10-00-00.txt",
	      "logs/obs/2026-12-03 10-00-00.txt", "logs/studio-engine/studio-engine-2026-12-04.log",
	      "logs/studio-engine/studio-engine-2026-12-03.log", "logs/studio-engine/studio-engine-2026-12-02.log",
	      "crashes/Crash 2026-12-04 10-00-00.txt", "crashes/Crash 2026-12-03 10-00-00.txt",
	      "crashes/Crash 2026-12-02 10-00-00.txt", "veyra.txt", "logs/veyra/headless.log"}) {
		CHECK(has(r.entries, e));
	}
	CHECK(!has(r.entries, "logs/obs/2026-12-02 10-00-00.txt"));
	CHECK(!has(r.entries, "crashes/Crash 2026-12-01 10-00-00.txt"));

	// Stored entries: the zip's bytes are the scrubbed text, so a plain search proves nothing leaked.
	const std::string zip = readFile(r.file);
	CHECK(!zip.empty());
	for (const std::string &secret :
	     {dpapiSecret, untaggedSecret, localSecret, wsPassword, streamKey, servicePassword, engineToken,
	      veyraToken, privateWord, privatePhrase, std::string("testuser")}) {
		CHECK(zip.find(secret) == std::string::npos);
	}
	CHECK(zip.find("keep-this-line") != std::string::npos);
	CHECK(zip.find("[performance-guard] facts gpu \"Test GPU\"") != std::string::npos);
	CHECK(zip.find("%USERPROFILE%\\AppData\\x") != std::string::npos);
	CHECK(zip.find("33.0.3-cf.96") != std::string::npos);
	CHECK(zip.find("VEYRA-LOG-END keep") != std::string::npos);  // the log's end is kept...
	CHECK(zip.find("VEYRA-LOG-START") == std::string::npos);     // ...and its start cut at the cap
	CHECK(zip.find("as the app's bridge sees it: {\"state\":\"ready\"") != std::string::npos);
	CHECK(zip.find("user-data-2.0.0\\headless.log") != std::string::npos);
	// Without a Veyra install: veyra.txt says so and there is no log entry.
	{
		cf::DiagnosticsInput none = in;
		none.veyraState.clear();
		none.veyraLog.clear();
		const cf::DiagnosticsResult rn = cf::createDiagnostics(none);
		CHECK(rn.ok && has(rn.entries, "veyra.txt") && !has(rn.entries, "logs/veyra/headless.log"));
		const std::string zn = readFile(rn.file);
		CHECK(zn.find("not available") != std::string::npos && zn.find("no Veyra install found") != std::string::npos);
	}

	// A second file never overwrites the first.
	const cf::DiagnosticsResult r2 = cf::createDiagnostics(in);
	CHECK(r2.ok && r2.file != r.file);
	CHECK(readFile(r.file) == zip);

	// Names: unique, with " (n)" when taken.
	SYSTEMTIME t{};
	t.wYear = 2026;
	t.wMonth = 12;
	t.wDay = 12;
	t.wHour = 13;
	t.wMinute = 5;
	t.wSecond = 9;
	CHECK(cf::diagnosticsFileName(t, 1) == L"CertiFried Studio diagnostics 2026-12-12 13-05-09.zip");
	CHECK(cf::diagnosticsFileName(t, 2) == L"CertiFried Studio diagnostics 2026-12-12 13-05-09 (2).zip");

	// No such folder: a plain error, nothing written.
	in.outDir = base / L"missing";
	const cf::DiagnosticsResult bad = cf::createDiagnostics(in);
	CHECK(!bad.ok && !bad.error.empty());
	CHECK(!fs::exists(base / L"missing"));

	// Cancelled before it starts: nothing left behind.
	in.outDir = out;
	const size_t before = std::distance(fs::directory_iterator(out), fs::directory_iterator());
	std::atomic<bool> cancel{true};
	const cf::DiagnosticsResult cancelled = cf::createDiagnostics(in, &cancel);
	CHECK(!cancelled.ok);
	CHECK(std::distance(fs::directory_iterator(out), fs::directory_iterator()) == static_cast<long long>(before));

	// wipeSecrets overwrites.
	std::vector<std::string> w = {"abcdef", "xyz123"};
	cf::wipeSecrets(w);
	CHECK(w[0] != "abcdef" && w[1] != "xyz123");

	fs::remove_all(base, ec);
	return CHECK_RESULT();
}
