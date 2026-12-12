#pragma once

// certifried-studio:// links (Task 2.8).
//
// Registration (HKCU\Software\Classes\certifried-studio, this user only):
//   (default) "URL:certifried-studio", "URL Protocol" "", shell\open\command (default) "<exe>" --cf-link "%1"
//   - At start (registerLinksAtStart): written only when the app is installed (not portable), Electron Studio is not
//     installed, and the command is not already the app's (service-rules.hpp shouldRegisterLinksAtStart). While
//     Electron Studio is installed it keeps its own registration, which it renews at its own start.
//   - app.registerLinks {} -> {registered}: Studio's "register links" button in the app's Studio dock (main.js
//     app:registerLinks -> setAsDefaultProtocolClient): always written, so the latest one asked wins.
//   Electron Studio counts as installed when its uninstall entry (HKCU or HKLM) names an exe that exists, when
//   %LOCALAPPDATA%\Programs\CertiFried Studio\CertiFried Studio.exe exists, or when the current link command is its
//   exe ("CertiFried Studio.exe") and that file exists.
//
// The pipe (LinkPipe): \\.\pipe\certifried-studio-app-link-<user SID>-<session id> (linkPipeName), served while the
// app runs. Build rules D01-D03 make a second copy started by a link ("<exe>" --cf-link <url>) write the link there
// and exit; that copy writes only to a pipe owned by its own user SID whose server is the same exe in the same logon
// session (a process of another account can run in this session, e.g. runas, but cannot own the pipe as this user).
// The pipe:
//   - is for this user only: its owner is set to this user's SID, its DACL allows only that SID, a Medium mandatory
//     label keeps Low-integrity (sandboxed) programs out, and PIPE_REJECT_REMOTE_CLIENTS refuses other machines;
//   - is made with FILE_FLAG_FIRST_PIPE_INSTANCE, and kept (one instance, reconnected) so nothing can take the name
//     in between; if another program already holds the name, links are off for this run (logged);
//   - reads one message per connection, at most 2048 bytes, within 2 s; a longer or slower one is dropped;
//   - passes on only certifried-studio:// links (isStudioLink), at most one each 200 ms; anything else is dropped and
//     logged at most once each 200 ms; the count of the rest is logged when the burst ends or the pipe stops.
// The link goes to the `onLink` callback (on the pipe's thread); the plugin sends studio-engine the event link {url},
// which the engine's shim turns into Electron's second-instance. Windows only.

#include "engine/host-methods.hpp"

#include <functional>
#include <memory>
#include <string>

namespace cf {

inline constexpr wchar_t kLinkClassesKey[] = L"Software\\Classes\\certifried-studio";

// The current HKCU\<classesKey>\shell\open\command, or "".
std::wstring readLinkCommand(const std::wstring &classesKey = kLinkClassesKey);
// Writes the registration for `exe` under HKCU\<classesKey>. "" on success, else what went wrong.
std::string writeLinkRegistration(const std::wstring &exe, const std::wstring &classesKey = kLinkClassesKey);
// See above. `currentCommand` is readLinkCommand().
bool electronStudioInstalled(const std::wstring &currentCommand);
// At FINISHED_LOADING. Logs what it did.
void registerLinksAtStart(const std::wstring &exe, bool portable);
// app.registerLinks on `methods`.
void addLinkMethods(HostMethods &methods, std::wstring exe);

// This process's pipe name (this user's SID, this logon session), or "" when Windows cannot say.
std::wstring currentLinkPipeName();

class LinkPipe {
public:
	using OnLink = std::function<void(const std::string &url)>;

	explicit LinkPipe(OnLink onLink);
	~LinkPipe(); // stop()
	LinkPipe(const LinkPipe &) = delete;
	LinkPipe &operator=(const LinkPipe &) = delete;

	// Makes the pipe and starts serving it. False when it cannot (logged); links then reach only a new start.
	bool start(const std::wstring &pipeName);
	// Stops serving and closes the pipe (waits for its thread, at most about 1 s).
	void stop();

	struct State;

private:
	std::shared_ptr<State> state_;
};

} // namespace cf
