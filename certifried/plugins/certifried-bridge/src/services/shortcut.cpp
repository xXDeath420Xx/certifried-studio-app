#include "services/shortcut.hpp"

#include "engine/host-shell.hpp"
#include "services/service-rules.hpp"
#include "services/win-text.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <string>
#include <vector>

namespace cf {

using nlohmann::json;

namespace {

// Releases a COM pointer at scope end.
template<class T> struct Com {
	T *p = nullptr;
	~Com()
	{
		if (p) {
			p->Release();
		}
	}
};

constexpr int kTextChars = 32768; // every IShellLinkW text fits (paths up to 32767, INFOTIPSIZE for the rest)

// Reads the shortcut; false when Windows cannot. Runs on the shell worker (COM initialised there).
bool readShortcut(const std::wstring &path, json &out)
{
	Com<IShellLinkW> link;
	if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link.p)))) {
		return false;
	}
	Com<IPersistFile> file;
	if (FAILED(link.p->QueryInterface(IID_PPV_ARGS(&file.p))) || FAILED(file.p->Load(path.c_str(), STGM_READ))) {
		return false;
	}
	std::vector<wchar_t> buf(kTextChars);
	auto text = [&buf](HRESULT hr) {
		// S_FALSE (nothing there) and failures read as ""; the buffer is always terminated.
		buf.back() = L'\0';
		return hr == S_OK ? toUtf8(std::wstring(buf.data())) : std::string();
	};
	buf[0] = L'\0';
	const std::string target = text(link.p->GetPath(buf.data(), kTextChars, nullptr, SLGP_UNCPRIORITY));
	buf[0] = L'\0';
	const std::string args = text(link.p->GetArguments(buf.data(), kTextChars));
	buf[0] = L'\0';
	const std::string cwd = text(link.p->GetWorkingDirectory(buf.data(), kTextChars));
	buf[0] = L'\0';
	const std::string description = text(link.p->GetDescription(buf.data(), kTextChars));
	buf[0] = L'\0';
	int iconIndex = 0;
	const std::string icon = text(link.p->GetIconLocation(buf.data(), kTextChars, &iconIndex));
	out = json{{"target", target},           {"args", args}, {"cwd", cwd},
		   {"description", description}, {"icon", icon}, {"iconIndex", iconIndex}};
	return true;
}

} // namespace

void addShortcutMethods(HostMethods &methods, std::weak_ptr<ShellWorker> worker)
{
	methods.add("shell.readShortcut", [worker](const json &params, Reply reply) {
		std::string path;
		const std::string why = parseShortcutPath(params, path);
		std::wstring wide;
		if (!why.empty() || !toWide(path, wide)) {
			reply.fail("bad_params", why.empty() ? "shell.readShortcut: the path is not valid text" : why);
			return;
		}
		const bool queued = postToShellWorker(worker, [wide, reply] {
			json result;
			if (readShortcut(wide, result)) {
				reply.ok(result);
			} else {
				reply.fail("failed", "Windows could not read the shortcut");
			}
		});
		if (!queued) {
			reply.fail("host_stopping", "the app is closing");
		}
	});
}

} // namespace cf
