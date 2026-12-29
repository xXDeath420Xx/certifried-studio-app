#pragma once

// Supervises headless Veyra (Task 5.4): <app>\veyra-headless\veyra-headless.exe, the Veyra fork's windowless engine
// (veyra-fork docs/HEADLESS.md), for the "Veyra (enhanced capture)" sources (plugins/veyra-source). No libobs, so
// tests/veyra-host-test.cpp drives it with a fake child.
//
//   - Started when a source asks (ensure(), about once a second while it wants Veyra), never at app start by itself.
//     Each start gets a new 16-hex session id and a new 64-hex token (BCryptGenRandom). The token goes to the child's
//     stdin as one line and is never on its command line or in a log. The child's ready line on stdout names its
//     control port.
//   - Command line (veyra-rules.hpp headlessCommandLine): --session, --control-port 0, --data-dir <the Veyra window's
//     own profile: <install>\runtime_local\user-data-2.0.0>, --runtime-root <install>\versions\<current-version.txt
//     line 1>, --parent-pid <the app>. No path inside the app's install folder is ever passed (the installer deletes
//     <app>\veyra-headless on every update). Every VEYRA_TEST_* variable is left out of its environment.
//   - The install is found as Veyra lays it out (veyra-rules.hpp installAt), in this order: the folder the person chose
//     with the app's own folder picker (Tools > CertiFried Studio > Veyra folder..., kept in `overrideFile` in the
//     bridge's config), Veyra's own "start when you sign in" Run entry, a running Veyra window or launcher, the official
//     installer's uninstall entries, %LOCALAPPDATA%\Programs\Veyra (NVIDIA|AMD), and the install found last time
//     (remembered in `memoryFile`, so a portable Veyra seen running once is found after it closed).
//   - Security (Task 5.4 ruling): the exe loads vendor DLLs from the runtime root, so no scene data, URL or command line
//     can choose it. Sources ask with no folder at all; scene collections are shared and imported. A runtime root inside
//     a `refusedDirs` folder (%TEMP%, Downloads, the scene-collection folder) is never used, whoever found it: the state
//     is "failed" with "Veyra cannot be used from this folder: ...".
//   - In a job object with KILL_ON_JOB_CLOSE (and DIE_ON_UNHANDLED_EXCEPTION), as studio-engine's (Task 2.6): it never
//     outlives the app. Its own job, not studio-engine's: an engine restart must not take Veyra down.
//   - An exit nobody asked for restarts it after Backoff::next() (Task 2.6's backoff) while a source still wants it;
//     after 3 failures in 10 minutes the notice callback fires (at most once per 10 minutes). Nothing here touches OBS
//     outputs: the stream and recording never depend on Veyra.
//   - No ensure() for 5 minutes: POST /quit (the child keeps running between uses for a fast resume, then goes); after
//     20 s already while the app's picture is used for nothing (setAppUsed(false)): its graphics memory is free then.
//   - A start does not wait for a new search: the install found last is used while its files are there. The running
//     programs (a search looks among them for a Veyra window) are listed at most once a minute: on a PC with many
//     of them Windows takes a second for that list.
//   - stop(): POST /quit, up to 2.5 s for the child to end, then the job is closed. Never starts again afterwards.
// ensure()/info() may be called from any thread and never wait on the child.

#include "engine/backoff.hpp"
#include "veyra/veyra-rules.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace cf::veyra {

struct HostConfig {
	std::filesystem::path exe;        // <app>\veyra-headless\veyra-headless.exe
	std::filesystem::path appDir;     // <app>
	std::filesystem::path memoryFile; // <config root>\plugin_config\certifried-bridge\veyra-install.txt
	std::filesystem::path overrideFile; // <config root>\plugin_config\certifried-bridge\veyra-folder.txt (the picker's)
	std::vector<std::filesystem::path> refusedDirs; // runtime roots inside these are never used
	uint32_t parentPid = 0;           // the app
	// Timings (tests shorten them).
	std::chrono::milliseconds wantedFor = Demand::kWantedFor;
	std::chrono::milliseconds idleQuit = Demand::kIdleQuit;
	std::chrono::milliseconds unseenQuit = Demand::kUnseenQuit;
	std::chrono::milliseconds readyTimeout{30000};
	std::chrono::milliseconds quitGrace{2500};
	// Tests: skip the machine-wide lookups (Run key, processes, uninstall entries, default folders).
	bool skipMachineLookups = false;
};

struct HostCallbacks {
	std::function<void(const std::string &line)> log;     // plain lines for the OBS log (never a token)
	std::function<void(const std::string &text)> notice;  // 3 failures in 10 minutes: show without blocking
};

class VeyraHost {
public:
	VeyraHost(HostConfig config, HostCallbacks callbacks);
	~VeyraHost(); // stop()
	VeyraHost(const VeyraHost &) = delete;
	VeyraHost &operator=(const VeyraHost &) = delete;

	// A source wants Veyra now. Starts it when it does not run. Returns the JSON of veyra-rules.hpp hostJson, with port,
	// session and token once it is ready.
	std::string ensure();
	// The same JSON without port, session and token, and without wanting Veyra (the source's properties).
	std::string info();
	// Whether the app's picture is used for anything (services/app-use.hpp). Any thread; true until it is called.
	void setAppUsed(bool used);
	// Final review m5 (diagnostics): <data dir>\headless.log of the running Veyra's install, else of the install the
	// last lookup found (call info() first); empty when there is none. And the running child's token, only to be removed
	// from the diagnostics file (empty when nothing runs). Any thread.
	std::filesystem::path headlessLog() const;
	std::string tokenForScrub() const;
	void stop();

	// The app's own folder picker only (Qt thread): the install folder the person chose (or a folder inside it). False,
	// with `why` in plain words, when it is not a usable Veyra install; nothing is written then. A running Veyra from
	// another install is restarted from the new one.
	bool setOverrideFolder(const std::filesystem::path &chosen, std::string &why);
	void clearOverride();
	std::filesystem::path overrideFolder() const;

	// Tests and the smoke test.
	uint32_t childPid() const;
	int starts() const { return starts_.load(); }

private:
	struct Child;
	void run();
	std::optional<VeyraInstall> findInstall();
	std::vector<std::filesystem::path> runningPrograms();
	void installChanged();
	std::filesystem::path rememberedRoot() const;
	bool launch(const VeyraInstall &install);
	void endChild(bool ask);
	std::string view(bool withSecrets);
	std::chrono::milliseconds now() const;
	void log(const std::string &line) const;

	HostConfig config_;
	HostCallbacks callbacks_;
	Backoff backoff_;
	FailureWindow failures_;
	const std::chrono::steady_clock::time_point epoch_ = std::chrono::steady_clock::now();

	mutable std::mutex mutex_; // everything below
	std::condition_variable wake_;
	bool stopping_ = false;
	Demand demand_;
	bool restartChild_ = false; // the install changed while it ran
	std::string state_ = "off";
	std::string text_;
	std::unique_ptr<Child> child_;
	std::optional<VeyraInstall> childInstall_;
	std::chrono::milliseconds nextStart_{0};
	// The last lookup, reused for 5 s (a lookup reads the registry and the process list).
	std::chrono::milliseconds lookupAt_{-1000000};
	std::optional<VeyraInstall> lookup_;
	std::atomic<int> starts_{0};

	std::mutex runningMutex_; // the list of running Veyra programs and its time
	std::chrono::milliseconds runningAt_{-1000000};
	std::vector<std::filesystem::path> running_;

	std::mutex stopMutex_;
	std::thread thread_;
};

} // namespace cf::veyra
