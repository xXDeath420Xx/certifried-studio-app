// loopback-http (Task 5.4): certifried/shared/loopback-http.hpp against a one-request server in this test, checking what
// headless Veyra's control API requires (veyra-fork docs/HEADLESS.md): Host exactly 127.0.0.1:<port>, the bearer token,
// no Origin or Sec-Fetch-*, a JSON content type with a body; and the client's limits: a timeout is reported as such, a
// body over the cap is refused, a bad path never connects.

#include <winsock2.h>
#include <ws2tcpip.h>

#include "loopback-http.hpp"

#include "check.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <string>
#include <thread>

namespace {

struct OneShotServer {
	SOCKET listener = INVALID_SOCKET;
	int port = 0;
	std::thread thread;
	std::string request; // what came in (headers and body)
	std::atomic<bool> accepted{false};

	// `answer`: the raw HTTP response; `delayMs`: wait this long before answering.
	bool start(std::string answer, int delayMs = 0)
	{
		listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		sockaddr_in a{};
		a.sin_family = AF_INET;
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		a.sin_port = 0;
		if (bind(listener, reinterpret_cast<sockaddr *>(&a), sizeof(a)) || listen(listener, 1)) {
			return false;
		}
		int len = sizeof(a);
		getsockname(listener, reinterpret_cast<sockaddr *>(&a), &len);
		port = ntohs(a.sin_port);
		thread = std::thread([this, answer = std::move(answer), delayMs]() {
			SOCKET c = accept(listener, nullptr, nullptr);
			if (c == INVALID_SOCKET) {
				return;
			}
			accepted = true;
			char buf[4096];
			// Headers, then the body by Content-Length.
			for (;;) {
				const int n = recv(c, buf, sizeof(buf), 0);
				if (n <= 0) {
					break;
				}
				request.append(buf, n);
				const auto end = request.find("\r\n\r\n");
				if (end != std::string::npos) {
					std::string lower = request.substr(0, end);
					std::transform(lower.begin(), lower.end(), lower.begin(),
						       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
					const auto cl = lower.find("content-length:");
					const size_t want = cl == std::string::npos ? 0 : std::stoul(lower.substr(cl + 15));
					if (request.size() >= end + 4 + want) {
						break;
					}
				}
			}
			Sleep(delayMs);
			send(c, answer.data(), static_cast<int>(answer.size()), 0);
			shutdown(c, SD_BOTH);
			closesocket(c);
		});
		return true;
	}
	~OneShotServer()
	{
		closesocket(listener);
		if (thread.joinable()) {
			thread.join();
		}
	}
};

std::string ok(const std::string &body, int status = 200)
{
	return "HTTP/1.1 " + std::to_string(status) + " X\r\nContent-Type: application/json\r\nContent-Length: " +
	       std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

bool hasLine(const std::string &request, const std::string &line)
{
	return request.find("\r\n" + line + "\r\n") != std::string::npos;
}

void getWithToken()
{
	OneShotServer s;
	CHECK(s.start(ok(R"({"state":"idle"})")));
	const cf_http::Response r = cf_http::request(s.port, "GET", "/status", "Tok-123_abc.~+/=", nullptr, 3000);
	CHECK(r.answered && !r.timedOut && r.status == 200);
	CHECK(r.body == R"({"state":"idle"})");
	s.thread.join();
	CHECK(s.request.rfind("GET /status HTTP/1.1\r\n", 0) == 0);
	CHECK(hasLine(s.request, "Host: 127.0.0.1:" + std::to_string(s.port)));
	CHECK(hasLine(s.request, "Authorization: Bearer Tok-123_abc.~+/="));
	std::string lower = s.request;
	std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	CHECK(lower.find("\r\norigin:") == std::string::npos);
	CHECK(lower.find("\r\nsec-fetch") == std::string::npos);
	CHECK(lower.find("\r\ncookie:") == std::string::npos);
	CHECK(lower.find("content-type:") == std::string::npos);
}

void postJson()
{
	OneShotServer s;
	CHECK(s.start(ok(R"({"ok":false,"error":"runtime_missing","message":"Install Veyra to use this."})", 409)));
	const std::string body = R"({"device":"Cam Link 4K"})";
	const cf_http::Response r = cf_http::request(s.port, "POST", "/start", "abcdefghijklmnop", &body, 3000);
	CHECK(r.answered && r.status == 409);
	CHECK(r.body.find("runtime_missing") != std::string::npos);
	s.thread.join();
	CHECK(s.request.rfind("POST /start HTTP/1.1\r\n", 0) == 0);
	CHECK(hasLine(s.request, "Content-Type: application/json"));
	CHECK(hasLine(s.request, "Content-Length: " + std::to_string(body.size())));
	CHECK(s.request.size() >= body.size() && s.request.substr(s.request.size() - body.size()) == body);
	// An empty POST body still says JSON.
	OneShotServer e;
	CHECK(e.start(ok(R"({"ok":true})")));
	const std::string empty;
	const cf_http::Response q = cf_http::request(e.port, "POST", "/quit", "abcdefghijklmnop", &empty, 3000);
	CHECK(q.answered && q.status == 200);
	e.thread.join();
	CHECK(hasLine(e.request, "Content-Type: application/json"));
}

void limits()
{
	// A server that answers too late: a timeout, reported as such.
	{
		OneShotServer s;
		CHECK(s.start(ok("{}"), 2500));
		const ULONGLONG t0 = GetTickCount64();
		const cf_http::Response r = cf_http::request(s.port, "GET", "/status", "abcdefghijklmnop", nullptr, 500);
		CHECK(!r.answered && r.timedOut);
		CHECK(GetTickCount64() - t0 < 2400);
	}
	// A body over the cap.
	{
		OneShotServer s;
		CHECK(s.start(ok(std::string(10000, 'x'))));
		const cf_http::Response r = cf_http::request(s.port, "GET", "/devices", "abcdefghijklmnop", nullptr, 3000, 4096);
		CHECK(!r.answered && r.tooLarge && r.body.empty());
	}
	// Nothing listening: no answer, quickly.
	{
		OneShotServer s;
		CHECK(s.start(ok("{}")));
		const int port = s.port;
		closesocket(s.listener);
		s.listener = INVALID_SOCKET;
		const cf_http::Response r = cf_http::request(port, "GET", "/status", "abcdefghijklmnop", nullptr, 2000);
		CHECK(!r.answered);
	}
	// Bad arguments never connect.
	{
		OneShotServer s;
		CHECK(s.start(ok("{}")));
		CHECK(!cf_http::request(s.port, "GET", "status", "t", nullptr, 1000).answered);
		CHECK(!cf_http::request(s.port, "GET", "/a b", "t", nullptr, 1000).answered);
		CHECK(!cf_http::request(s.port, "GET", "/x\r\nOrigin: y", "t", nullptr, 1000).answered);
		CHECK(!cf_http::request(s.port, "GET", "/status", "tok\r\nX: y", nullptr, 1000).answered);
		CHECK(!cf_http::request(0, "GET", "/status", "t", nullptr, 1000).answered);
		CHECK(!cf_http::request(70000, "GET", "/status", "t", nullptr, 1000).answered);
		Sleep(100);
		CHECK(!s.accepted.load());
	}
}

} // namespace

int main()
{
	WSADATA wsa;
	WSAStartup(MAKEWORD(2, 2), &wsa);
	getWithToken();
	postJson();
	limits();
	WSACleanup();
	return CHECK_RESULT();
}
