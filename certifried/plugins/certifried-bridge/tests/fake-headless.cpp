// cf-fake-veyra-headless (Task 5.4, tests only, never shipped): stands in for veyra-headless.exe in
// tests/veyra-host-test.cpp. It follows the exe's launch contract (veyra-fork docs/HEADLESS.md): the arguments, one
// token line on stdin, one ready line on stdout, then a control server on 127.0.0.1 that requires Host and the bearer
// token. GET /status answers what it was given: {"state":"idle","session","dataDir","runtimeRoot","parentPid",
// "envClean"} (envClean: no VEYRA_TEST_* variable reached it). POST /quit ends it with exit code 0.
// CF_FAKE_HEADLESS_MODE (read once at start): "crash" ends it (exit 3) 300 ms after the ready line; "badready" writes
// {"ready":false,...} and exits 2; "silent" never writes a ready line; "deaf" ignores /quit.

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <string>

namespace {

std::string narrow(const std::wstring &w)
{
	const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
	std::string s(n > 0 ? n - 1 : 0, '\0');
	if (n > 1) {
		WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
	}
	return s;
}

std::string jsonText(const std::string &s)
{
	std::string out = "\"";
	for (char c : s) {
		if (c == '"' || c == '\\') {
			out += '\\';
		}
		out += c;
	}
	return out + "\"";
}

void writeLine(const std::string &line)
{
	const std::string text = line + "\n";
	DWORD n = 0;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text.data(), static_cast<DWORD>(text.size()), &n, nullptr);
	CloseHandle(GetStdHandle(STD_OUTPUT_HANDLE));
}

bool envClean()
{
	bool clean = true;
	if (wchar_t *env = GetEnvironmentStringsW()) {
		for (const wchar_t *p = env; *p; p += wcslen(p) + 1) {
			if (_wcsnicmp(p, L"VEYRA_TEST_", 11) == 0) {
				clean = false;
			}
		}
		FreeEnvironmentStringsW(env);
	}
	return clean;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
	int argc = 0;
	LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	std::wstring session, dataDir, runtimeRoot, port, parent;
	for (int i = 1; i + 1 < argc; i += 2) {
		const std::wstring a = argv[i];
		const std::wstring v = argv[i + 1];
		if (a == L"--session") {
			session = v;
		} else if (a == L"--data-dir") {
			dataDir = v;
		} else if (a == L"--runtime-root") {
			runtimeRoot = v;
		} else if (a == L"--control-port") {
			port = v;
		} else if (a == L"--parent-pid") {
			parent = v;
		}
	}
	wchar_t modeBuf[64]{};
	GetEnvironmentVariableW(L"CF_FAKE_HEADLESS_MODE", modeBuf, 64);
	const std::wstring mode = modeBuf;
	const bool clean = envClean();

	std::string token;
	char c = 0;
	DWORD got = 0;
	while (token.size() < 300 && ReadFile(GetStdHandle(STD_INPUT_HANDLE), &c, 1, &got, nullptr) && got == 1 && c != '\n') {
		token += c;
	}
	if (session.size() != 16 || port != L"0" || token.size() < 16) {
		writeLine(R"({"ready":false,"error":"bad arguments"})");
		return 2;
	}
	if (mode == L"badready") {
		writeLine(R"({"ready":false,"error":"--runtime-root needs a local absolute folder"})");
		return 2;
	}

	WSADATA wsa;
	WSAStartup(MAKEWORD(2, 2), &wsa);
	SOCKET l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bind(l, reinterpret_cast<sockaddr *>(&a), sizeof(a));
	listen(l, 4);
	int len = sizeof(a);
	getsockname(l, reinterpret_cast<sockaddr *>(&a), &len);
	const int p = ntohs(a.sin_port);
	if (mode != L"silent") {
		writeLine("{\"ready\":true,\"port\":" + std::to_string(p) + "}");
	}
	if (mode == L"crash") {
		Sleep(300);
		return 3;
	}
	const std::string host = "Host: 127.0.0.1:" + std::to_string(p) + "\r\n";
	const std::string auth = "Authorization: Bearer " + token + "\r\n";
	for (;;) {
		SOCKET s = accept(l, nullptr, nullptr);
		if (s == INVALID_SOCKET) {
			return 4;
		}
		std::string req;
		char buf[4096];
		while (req.find("\r\n\r\n") == std::string::npos && req.size() < 16384) {
			const int n = recv(s, buf, sizeof(buf), 0);
			if (n <= 0) {
				break;
			}
			req.append(buf, n);
		}
		std::string status = "200 OK", body;
		bool quit = false;
		if (req.find(host) == std::string::npos) {
			status = "403 Forbidden";
			body = R"({"ok":false,"error":"forbidden"})";
		} else if (req.find(auth) == std::string::npos) {
			status = "401 Unauthorized";
			body = R"({"ok":false,"error":"unauthorized"})";
		} else if (req.rfind("GET /status ", 0) == 0) {
			body = "{\"state\":\"idle\",\"session\":" + jsonText(narrow(session)) + ",\"dataDir\":" +
			       jsonText(narrow(dataDir)) + ",\"runtimeRoot\":" + jsonText(narrow(runtimeRoot)) +
			       ",\"parentPid\":" + jsonText(narrow(parent)) + ",\"envClean\":" + (clean ? "true" : "false") + "}";
		} else if (req.rfind("POST /quit ", 0) == 0) {
			body = R"({"ok":true})";
			quit = mode != L"deaf";
		} else {
			status = "404 Not Found";
			body = R"({"ok":false,"error":"not_found"})";
		}
		const std::string out = "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " +
					std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
		send(s, out.data(), static_cast<int>(out.size()), 0);
		shutdown(s, SD_BOTH);
		closesocket(s);
		if (quit) {
			return 0;
		}
	}
}
