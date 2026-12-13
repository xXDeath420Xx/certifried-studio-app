// Task 3.4: the diagnostics zip. The bytes are read back here by a small parser (signatures, sizes, CRC-32, names, the
// central directory and its end record), and the same archive is opened by Windows' own tar.exe (bsdtar, which reads
// zip), so the file opens with tools other than ours. Names are refused when unsafe; limits are enforced.

#include <windows.h>

#include <cstring>
#include <string>
#include <vector>

#include "check.hpp"
#include "services/zip-writer.hpp"

using namespace cf;

static uint16_t u16(const std::string &s, size_t at)
{
	return static_cast<uint16_t>(static_cast<unsigned char>(s[at]) | (static_cast<unsigned char>(s[at + 1]) << 8));
}
static uint32_t u32(const std::string &s, size_t at)
{
	return static_cast<uint32_t>(u16(s, at)) | (static_cast<uint32_t>(u16(s, at + 2)) << 16);
}

struct Parsed {
	bool ok = false;
	std::vector<std::pair<std::string, std::string>> files;
};

static Parsed parse(const std::string &zip)
{
	Parsed p;
	if (zip.size() < 22) {
		return p;
	}
	const size_t eocd = zip.size() - 22;
	if (u32(zip, eocd) != 0x06054b50) {
		return p;
	}
	const uint16_t count = u16(zip, eocd + 10);
	const uint32_t cdSize = u32(zip, eocd + 12);
	const uint32_t cdOffset = u32(zip, eocd + 16);
	if (u16(zip, eocd + 8) != count || cdOffset + cdSize != eocd) {
		return p;
	}
	size_t at = cdOffset;
	for (uint16_t i = 0; i < count; ++i) {
		if (u32(zip, at) != 0x02014b50) {
			return p;
		}
		const uint16_t flags = u16(zip, at + 8);
		const uint16_t method = u16(zip, at + 10);
		const uint32_t crc = u32(zip, at + 16);
		const uint32_t csize = u32(zip, at + 20);
		const uint32_t usize = u32(zip, at + 24);
		const uint16_t nlen = u16(zip, at + 28);
		const uint16_t xlen = u16(zip, at + 30);
		const uint16_t clen = u16(zip, at + 32);
		const uint32_t local = u32(zip, at + 42);
		const std::string name = zip.substr(at + 46, nlen);
		if (!(flags & 0x0800) || method != 0 || csize != usize) {
			return p;
		}
		// The local header says the same.
		if (u32(zip, local) != 0x04034b50 || u32(zip, local + 14) != crc || u32(zip, local + 18) != csize ||
		    u16(zip, local + 26) != nlen || zip.compare(local + 30, nlen, name) != 0) {
			return p;
		}
		const size_t dataAt = local + 30 + nlen + u16(zip, local + 28);
		const std::string data = zip.substr(dataAt, usize);
		if (crc32(data.data(), data.size()) != crc) {
			return p;
		}
		p.files.emplace_back(name, data);
		at += 46 + nlen + xlen + clen;
	}
	p.ok = at == eocd;
	return p;
}

static std::string build(const std::vector<std::pair<std::string, std::string>> &files, bool *allOk = nullptr)
{
	std::string out;
	ZipWriter z(
		[&](const char *d, size_t n) {
			out.append(d, n);
			return true;
		},
		dosTime(13, 45, 30), dosDate(2026, 12, 12));
	bool ok = true;
	for (const auto &f : files) {
		ok = z.add(f.first, f.second) && ok;
	}
	ok = z.finish() && ok;
	if (allOk) {
		*allOk = ok;
	}
	return out;
}

// Runs %SystemRoot%\System32\tar.exe -xOf <zip> <name> and returns its stdout ("" when it fails).
static std::string tarExtract(const std::wstring &zipPath, const std::string &name)
{
	wchar_t sys[MAX_PATH] = {};
	GetSystemDirectoryW(sys, MAX_PATH);
	const std::wstring tar = std::wstring(sys) + L"\\tar.exe";
	if (GetFileAttributesW(tar.c_str()) == INVALID_FILE_ATTRIBUTES) {
		std::printf("tar.exe not found; skipping the interop check\n");
		return "SKIP";
	}
	SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
	HANDLE readPipe = nullptr, writePipe = nullptr;
	if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) {
		return {};
	}
	SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdOutput = writePipe;
	si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
	si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
	const std::wstring wname(name.begin(), name.end()); // ASCII names in this test
	std::wstring cmd = L"\"" + tar + L"\" -xOf \"" + zipPath + L"\" \"" + wname + L"\"";
	PROCESS_INFORMATION pi{};
	const BOOL started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
					    nullptr, &si, &pi);
	CloseHandle(writePipe);
	std::string out;
	if (started) {
		char buf[4096];
		DWORD got = 0;
		while (ReadFile(readPipe, buf, sizeof(buf), &got, nullptr) && got > 0) {
			out.append(buf, got);
		}
		WaitForSingleObject(pi.hProcess, 10000);
		DWORD code = 1;
		GetExitCodeProcess(pi.hProcess, &code);
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
		if (code != 0) {
			out.clear();
		}
	}
	CloseHandle(readPipe);
	return out;
}

static void roundTrip()
{
	std::string big(300000, '\0');
	for (size_t i = 0; i < big.size(); ++i) {
		big[i] = static_cast<char>((i * 31 + 7) & 0xFF);
	}
	const std::vector<std::pair<std::string, std::string>> files = {
		{"README.txt", "CertiFried Studio diagnostics\r\n"},
		{"logs/obs/2026-12-12 13-45-30.txt", "line 1\r\nline 2\r\n"},
		{"logs/empty.txt", ""},
		{"binary.bin", big},
		{"caf\xC3\xA9/\xE4\xB8\xAD\xE6\x96\x87.txt", "unicode name"},
	};
	bool ok = false;
	const std::string zip = build(files, &ok);
	CHECK(ok);
	const Parsed p = parse(zip);
	CHECK(p.ok);
	CHECK(p.files == files);

	// Known CRC-32 values (APPNOTE polynomial): "123456789" -> CBF43926.
	CHECK(crc32("123456789", 9) == 0xCBF43926u);
	CHECK(crc32("", 0) == 0);
	// Incremental equals one pass.
	CHECK(crc32("56789", 5, crc32("1234", 4)) == 0xCBF43926u);

	// Windows' tar.exe opens it. (Without the non-ASCII name: tar.exe cannot print such a name in the console's code page
	// and then exits with an error; Explorer reads UTF-8 names. The diagnostics file's names are ASCII.)
	std::vector<std::pair<std::string, std::string>> ascii(files.begin(), files.end() - 1);
	const std::string zipAscii = build(ascii, &ok);
	CHECK(ok);
	wchar_t tmp[MAX_PATH] = {};
	GetTempPathW(MAX_PATH, tmp);
	const std::wstring path =
		std::wstring(tmp) + L"cf-zip-test-" + std::to_wstring(GetCurrentProcessId()) + L".zip";
	HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	CHECK(h != INVALID_HANDLE_VALUE);
	DWORD written = 0;
	WriteFile(h, zipAscii.data(), static_cast<DWORD>(zipAscii.size()), &written, nullptr);
	CloseHandle(h);
	const std::string got = tarExtract(path, "logs/obs/2026-12-12 13-45-30.txt");
	CHECK(got == "SKIP" || got == "line 1\r\nline 2\r\n");
	const std::string gotBig = tarExtract(path, "binary.bin");
	CHECK(gotBig == "SKIP" || gotBig == big);
	DeleteFileW(path.c_str());
}

static void dates()
{
	CHECK(dosTime(13, 45, 30) == ((13 << 11) | (45 << 5) | 15));
	CHECK(dosDate(2026, 12, 12) == (((2026 - 1980) << 9) | (12 << 5) | 12));
	CHECK(dosDate(1970, 1, 1) == ((0 << 9) | (1 << 5) | 1)); // clamped to 1980
}

static void names()
{
	CHECK(zipNameOk("a.txt"));
	CHECK(zipNameOk("logs/obs/x y.txt"));
	CHECK(!zipNameOk(""));
	CHECK(!zipNameOk("/abs.txt"));
	CHECK(!zipNameOk("a\\b.txt"));
	CHECK(!zipNameOk("../up.txt"));
	CHECK(!zipNameOk("a/../b.txt"));
	CHECK(!zipNameOk("a/./b.txt"));
	CHECK(!zipNameOk("c:/x.txt"));
	CHECK(!zipNameOk("a//b.txt"));
	CHECK(!zipNameOk("dir/"));
	CHECK(!zipNameOk(std::string("a\nb")));
	CHECK(!zipNameOk(std::string(256, 'a')));

	// A refused name fails the writer, and finish() reports it.
	bool ok = true;
	build({{"good.txt", "x"}, {"../bad.txt", "y"}}, &ok);
	CHECK(!ok);
	// Duplicate names are refused.
	build({{"same.txt", "x"}, {"same.txt", "y"}}, &ok);
	CHECK(!ok);
}

static void sinkFails()
{
	int calls = 0;
	ZipWriter z([&](const char *, size_t) { return ++calls < 2; }, 0, 0);
	z.add("a.txt", "abc");
	CHECK(!z.add("b.txt", "def"));
	CHECK(!z.finish());
	CHECK(!z.ok());
}

int main()
{
	roundTrip();
	dates();
	names();
	sinkFails();
	return CHECK_RESULT();
}
