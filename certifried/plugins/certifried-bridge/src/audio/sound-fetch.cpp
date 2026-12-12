#include "audio/sound-fetch.hpp"

#include "services/win-text.hpp"

#include <winhttp.h>

#include <algorithm>

namespace cf {

namespace {

struct Handle {
	HINTERNET h = nullptr;
	explicit Handle(HINTERNET handle) : h(handle) {}
	~Handle()
	{
		if (h) {
			WinHttpCloseHandle(h);
		}
	}
	Handle(const Handle &) = delete;
	Handle &operator=(const Handle &) = delete;
};

} // namespace

LoopbackResponse loopbackGet(int port, const std::string &pathAndQuery, const std::string &cookie, bool readBody,
			     std::size_t maxBody, const std::function<bool(std::size_t total)> &reserve,
			     const std::atomic<bool> &abort)
{
	LoopbackResponse r;
	std::wstring path, cookieLine;
	if (port <= 0 || port > 65535 || pathAndQuery.empty() || pathAndQuery[0] != '/' ||
	    !toWide(pathAndQuery, path) || (!cookie.empty() && !toWide("Cookie: " + cookie, cookieLine))) {
		return r;
	}
	Handle session(WinHttpOpen(L"CertiFried-Studio", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
				   WINHTTP_NO_PROXY_BYPASS, 0));
	if (!session.h) {
		return r;
	}
	WinHttpSetTimeouts(session.h, 5000, 5000, 5000, 15000);
	Handle connect(WinHttpConnect(session.h, L"127.0.0.1", (INTERNET_PORT)port, 0));
	if (!connect.h) {
		return r;
	}
	Handle request(WinHttpOpenRequest(connect.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
					  WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
	if (!request.h) {
		return r;
	}
	DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION |
		    WINHTTP_DISABLE_KEEP_ALIVE;
	WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
	if (!cookieLine.empty() &&
	    !WinHttpAddRequestHeaders(request.h, cookieLine.c_str(), (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD)) {
		return r;
	}
	if (abort.load()) {
		r.result = LoopbackResponse::Result::Aborted;
		return r;
	}
	if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
	    !WinHttpReceiveResponse(request.h, nullptr)) {
		return r;
	}
	DWORD status = 0, size = sizeof(status);
	if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				 WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
		return r;
	}
	r.status = (int)status;
	for (DWORD index = 0; index < 32;) {
		DWORD bytes = 0;
		const DWORD before = index;
		WinHttpQueryHeaders(request.h, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &bytes,
				    &index);
		if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0 || bytes > 16384) {
			break;
		}
		std::wstring value(bytes / sizeof(wchar_t), L'\0');
		index = before;
		if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX,
					 value.data(), &bytes, &index)) {
			break;
		}
		value.resize(bytes / sizeof(wchar_t));
		r.setCookies.push_back(toUtf8(value));
	}
	if (readBody && status == 200) {
		// The declared length first: over the cap or the budget, nothing is read.
		ULONGLONG declared = 0;
		DWORD declaredSize = sizeof(declared);
		const bool hasLength = WinHttpQueryHeaders(request.h,
							   WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER64,
							   WINHTTP_HEADER_NAME_BY_INDEX, &declared, &declaredSize,
							   WINHTTP_NO_HEADER_INDEX) != FALSE;
		if (hasLength) {
			if (declared > maxBody) {
				r.result = LoopbackResponse::Result::TooLarge;
				return r;
			}
			if (reserve && !reserve((std::size_t)declared)) {
				r.result = LoopbackResponse::Result::OverBudget;
				return r;
			}
			r.body.reserve((std::size_t)declared);
		}
		for (;;) {
			if (abort.load()) {
				r.result = LoopbackResponse::Result::Aborted;
				return r;
			}
			DWORD avail = 0;
			if (!WinHttpQueryDataAvailable(request.h, &avail)) {
				return r; // Failed: the answer broke off
			}
			if (avail == 0) {
				break;
			}
			const std::size_t limit = hasLength ? (std::size_t)declared : maxBody;
			if (r.body.size() + avail > limit) {
				r.result = LoopbackResponse::Result::TooLarge;
				r.body.clear();
				return r;
			}
			if (!hasLength && r.body.size() + avail > r.body.capacity()) {
				// No declared length: grow by doubling (up to the cap), and count what is allocated, not only
				// what is filled.
				const std::size_t want =
					std::min(limit, std::max(r.body.size() + avail, r.body.capacity() * 2));
				if (reserve && !reserve(want)) {
					r.result = LoopbackResponse::Result::OverBudget;
					r.body.clear();
					return r;
				}
				r.body.reserve(want);
			}
			const std::size_t at = r.body.size();
			r.body.resize(at + avail);
			DWORD read = 0;
			if (!WinHttpReadData(request.h, r.body.data() + at, avail, &read)) {
				return r;
			}
			r.body.resize(at + read);
		}
	}
	r.result = LoopbackResponse::Result::Ok;
	return r;
}

} // namespace cf
