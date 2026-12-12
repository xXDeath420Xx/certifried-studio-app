#pragma once

// One GET to studio-engine's page server on 127.0.0.1 (Task 2.10): its /auth for the session cookie, and /sounds/<name>
// for a sound's bytes. WinHTTP, synchronous, on the caller's thread. Never through a proxy, never follows a redirect
// (GET /auth answers 302 to the dock's page, which is not wanted here), never stores or sends cookies by itself, and
// sends Host: 127.0.0.1:<port> with no Origin (renderer-server.js accepts exactly that). The address, the token in
// /auth?t= and the cookie are never logged.

#include <atomic>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace cf {

struct LoopbackResponse {
	enum class Result {
		Ok,       // an HTTP answer came: see status
		Failed,   // no answer (refused, timed out, reset)
		Aborted,  // `abort` became true
		TooLarge, // the body is over maxBody (said by Content-Length before anything is read, or while reading)
		OverBudget, // `reserve` said no
	};
	Result result = Result::Failed;
	int status = 0;
	std::vector<unsigned char> body;
	std::vector<std::string> setCookies; // every Set-Cookie header
};

// GET http://127.0.0.1:<port><pathAndQuery> with `cookie` as the Cookie header ("" for none). The body is read only
// when `readBody` and the status is 200. 5 s to connect and send, 15 s for each read.
// Memory: `reserve(total)` is asked before the body may grow to `total` bytes: once for the whole Content-Length when
// the answer has one (and the buffer is allocated once), else before each chunk. A Content-Length over maxBody is refused
// before anything is read; a body longer than its Content-Length is refused too.
LoopbackResponse loopbackGet(int port, const std::string &pathAndQuery, const std::string &cookie, bool readBody,
			     std::size_t maxBody, const std::function<bool(std::size_t total)> &reserve,
			     const std::atomic<bool> &abort);

} // namespace cf
