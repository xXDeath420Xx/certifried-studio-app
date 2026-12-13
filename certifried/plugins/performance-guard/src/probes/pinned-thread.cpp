#include "pinned-thread.hpp"

#include <memory>

namespace cf::guard {
namespace {

struct ThreadContext {
	std::function<void()> fn;
	HMODULE module = nullptr;
};

DWORD WINAPI pinnedThreadProc(LPVOID param)
{
	auto *ctx = static_cast<ThreadContext *>(param);
	const HMODULE module = ctx->module;
	try {
		ctx->fn();
	} catch (...) {
		// Never let an exception end the process from a worker thread.
	}
	try {
		delete ctx; // runs the destructors of what fn captured, while the module is still pinned
	} catch (...) {
	}
	FreeLibraryAndExitThread(module, 0);
}

} // namespace

bool startPinnedThread(std::function<void()> fn, HANDLE *thread)
{
	if (thread) {
		*thread = nullptr;
	}
	if (!fn) {
		return false;
	}
	HMODULE module = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&pinnedThreadProc),
				&module)) {
		return false;
	}
	std::unique_ptr<ThreadContext> ctx;
	try {
		ctx = std::make_unique<ThreadContext>();
		ctx->fn = std::move(fn);
	} catch (...) {
		FreeLibrary(module);
		return false;
	}
	ctx->module = module;
	HANDLE h = CreateThread(nullptr, 0, &pinnedThreadProc, ctx.get(), 0, nullptr);
	if (!h) {
		FreeLibrary(module);
		return false;
	}
	ctx.release(); // the thread owns it now
	if (thread) {
		*thread = h;
	} else {
		CloseHandle(h);
	}
	return true;
}

} // namespace cf::guard
