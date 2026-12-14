#pragma once

// One HTTP/1.1 request to a control API on 127.0.0.1 (Task 5.4: headless Veyra's, veyra-fork docs/HEADLESS.md),
// header-only so the bridge (which supervises veyra-headless.exe and asks it to quit) and the Veyra source (which
// starts, stops and reads it) send requests the same way without linking each other. Synchronous, on the caller's
// thread: never call it from OBS's render, audio or tick threads, or with a long timeout from the Qt thread.
//
//   - Always 127.0.0.1:<port>, plain sockets: no proxy, no redirects, no cookies, one request per connection.
//   - Sends exactly: the request line, Host: 127.0.0.1:<port>, Authorization: Bearer <token>, Connection: close, and
//     with a body Content-Type: application/json and Content-Length. No Origin or Sec-Fetch-* (the API refuses them).
//     The token is never logged; the request text holding it is wiped after sending.
//   - `timeoutMs` is ONE deadline for the whole request (connect, send, the answer): a server that does not answer in
//     time is reported as timedOut, which the caller treats as "busy". (WinHTTP was tried first: it clamps short
//     timeouts and doubles others, so "busy within 1 s" could not be kept with it.)
//   - The answer is read until the server closes the connection or Content-Length is reached, at most maxBody bytes of
//     body and 16 KiB of headers. Chunked answers are not accepted (the control API never sends them).
// Include it before <windows.h> (it brings <winsock2.h>). Links ws2_32.

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <string>

namespace cf_http {

struct Response {
	bool answered = false; // an HTTP answer came: see status and body
	bool timedOut = false; // no complete answer before the deadline
	bool tooLarge = false; // the answer was over the limits (answered stays false)
	int status = 0;
	std::string body;
};

namespace detail {

using Clock = std::chrono::steady_clock;

struct Socket {
	SOCKET s = INVALID_SOCKET;
	~Socket()
	{
		if (s != INVALID_SOCKET) {
			closesocket(s);
		}
	}
};

// Milliseconds left until `deadline`, at least 0.
inline long msLeft(Clock::time_point deadline)
{
	const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
	return left > 0 ? static_cast<long>(left) : 0;
}

// Waits until `s` is readable (read) or writable (!read), or the deadline passes. false: timed out or failed.
inline bool waitFor(SOCKET s, bool read, Clock::time_point deadline, bool &timedOut)
{
	const long left = msLeft(deadline);
	if (left <= 0) {
		timedOut = true;
		return false;
	}
	fd_set set;
	FD_ZERO(&set);
	FD_SET(s, &set);
	fd_set err;
	FD_ZERO(&err);
	FD_SET(s, &err);
	timeval tv{left / 1000, (left % 1000) * 1000};
	const int n = select(0, read ? &set : nullptr, read ? nullptr : &set, &err, &tv);
	if (n == 0) {
		timedOut = true;
		return false;
	}
	return n > 0 && !FD_ISSET(s, &err);
}

inline bool printable(const std::string &s)
{
	return std::all_of(s.begin(), s.end(), [](char c) { return c >= 0x21 && c <= 0x7E; });
}

inline std::string lower(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return s;
}

// The WSAStartup this header needs, once per process (never cleaned up: Winsock stays loaded with the plugin).
inline bool winsockReady()
{
	static const bool ok = [] {
		WSADATA wsa;
		return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
	}();
	return ok;
}

} // namespace detail

constexpr std::size_t kMaxHeaderBytes = 16 * 1024;

// method: "GET" or "POST"; path: "/status" etc. (printable ASCII); jsonBody: nullptr for none. Bad arguments make no
// request at all.
inline Response request(int port, const std::string &method, const std::string &path, const std::string &token,
			const std::string *jsonBody, int timeoutMs, std::size_t maxBody = 256 * 1024)
{
	using namespace detail;
	Response r;
	if (port <= 0 || port > 65535 || (method != "GET" && method != "POST") || path.empty() || path[0] != '/' ||
	    path.size() > 256 || !printable(path) || token.empty() || token.size() > 512 || !printable(token) ||
	    timeoutMs <= 0 || (jsonBody && jsonBody->size() > 1024 * 1024) || !winsockReady()) {
		return r;
	}
	const Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);

	Socket sock;
	sock.s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sock.s == INVALID_SOCKET) {
		return r;
	}
	u_long nonBlocking = 1;
	ioctlsocket(sock.s, FIONBIO, &nonBlocking);
	sockaddr_in addr{};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = htons(static_cast<u_short>(port));
	if (connect(sock.s, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0) {
		if (WSAGetLastError() != WSAEWOULDBLOCK || !waitFor(sock.s, false, deadline, r.timedOut)) {
			return r;
		}
		int err = 0, len = sizeof(err);
		if (getsockopt(sock.s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&err), &len) != 0 || err != 0) {
			return r;
		}
	}

	std::string req = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
			  "\r\nAuthorization: Bearer " + token + "\r\nConnection: close\r\n";
	if (jsonBody) {
		req += "Content-Type: application/json\r\nContent-Length: " + std::to_string(jsonBody->size()) + "\r\n\r\n";
		req += *jsonBody;
	} else {
		req += "\r\n";
	}
	std::size_t sent = 0;
	bool sendOk = true;
	while (sent < req.size()) {
		const int n = send(sock.s, req.data() + sent, static_cast<int>(std::min<std::size_t>(req.size() - sent, 65536)), 0);
		if (n > 0) {
			sent += static_cast<std::size_t>(n);
			continue;
		}
		if (n == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK && waitFor(sock.s, false, deadline, r.timedOut)) {
			continue;
		}
		sendOk = false;
		break;
	}
	SecureZeroMemory(req.data(), req.size());
	if (!sendOk) {
		return r;
	}

	// The answer: headers, then the body by Content-Length or until the server closes.
	std::string in;
	std::size_t headerEnd = std::string::npos;
	long long contentLength = -1;
	char buf[8192];
	for (;;) {
		if (headerEnd != std::string::npos && contentLength >= 0 &&
		    in.size() - headerEnd >= static_cast<std::size_t>(contentLength)) {
			break;
		}
		if (!waitFor(sock.s, true, deadline, r.timedOut)) {
			return r;
		}
		const int n = recv(sock.s, buf, sizeof(buf), 0);
		if (n == 0) {
			break; // closed by the server
		}
		if (n < 0) {
			if (WSAGetLastError() == WSAEWOULDBLOCK) {
				continue;
			}
			return r;
		}
		in.append(buf, static_cast<std::size_t>(n));
		if (headerEnd == std::string::npos) {
			const std::size_t end = in.find("\r\n\r\n");
			if (end == std::string::npos) {
				if (in.size() > kMaxHeaderBytes) {
					r.tooLarge = true;
					return r;
				}
				continue;
			}
			if (end > kMaxHeaderBytes) {
				r.tooLarge = true;
				return r;
			}
			headerEnd = end + 4;
			const std::string head = lower(in.substr(0, end));
			if (head.find("\r\ntransfer-encoding:") != std::string::npos) {
				return r; // not used by the control API
			}
			const std::size_t cl = head.find("\r\ncontent-length:");
			if (cl != std::string::npos) {
				const char *p = head.c_str() + cl + 17;
				while (*p == ' ' || *p == '\t') {
					++p;
				}
				char *stop = nullptr;
				const long long v = std::strtoll(p, &stop, 10);
				if (stop == p || v < 0) {
					return r;
				}
				contentLength = v;
				if (static_cast<unsigned long long>(v) > maxBody) {
					r.tooLarge = true;
					return r;
				}
			}
		}
		if (headerEnd != std::string::npos && in.size() - headerEnd > maxBody) {
			r.tooLarge = true;
			return r;
		}
	}
	if (headerEnd == std::string::npos || in.compare(0, 9, "HTTP/1.1 ") != 0 && in.compare(0, 9, "HTTP/1.0 ") != 0) {
		return r;
	}
	const int status = std::atoi(in.c_str() + 9);
	if (status < 100 || status > 599) {
		return r;
	}
	std::string body = in.substr(headerEnd);
	if (contentLength >= 0) {
		if (body.size() < static_cast<std::size_t>(contentLength)) {
			return r; // cut short
		}
		body.resize(static_cast<std::size_t>(contentLength));
	}
	r.answered = true;
	r.status = status;
	r.body = std::move(body);
	return r;
}

} // namespace cf_http
