#pragma once

// Supervises studio-engine (Task 2.6): `<app>\studio-engine\node.exe app\src\engine\engine-main.js`, cwd
// `<app>\studio-engine`, in a Windows job object, talking the framed stdio protocol (host-link.hpp).
//
//   - Start: a job with JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE; CreateProcessW suspended with no window; assign to the job;
//     resume. stdin, stdout and stderr are pipes. The first stdin line is the handshake (engine-config.hpp) with a new
//     per-start token (32 random bytes from BCryptGenRandom, hex).
//   - stdout and stderr are read on their own threads, always: Node writes both synchronously on Windows, so an
//     undrained pipe would stop the engine's event loop. stderr lines go to <logs>\studio-engine-<date>.log; a line
//     holding the token (or the OBS password) is refused before it is written.
//   - Every process the engine starts stays in the job (BREAKAWAY_OK, not SILENT_BREAKAWAY_OK; Task 2.10b) and ends
//     with the engine; the user's programs are started by the app itself (shell.open / shell.launch /
//     shell.runScript), outside the job. When the engine exits, its own helpers left over (children with an image
//     inside engineDir or userData, started after it) are still ended, as a safety net; nothing else is touched.
//   - Once stop() has begun, engine requests are answered at once with error 'host_stopping'.
//   - Any exit the bridge did not ask for (exit code 0 included) restarts the engine after Backoff::next(). After 3
//     failures in 10 minutes the notice callback fires (at most once per 10 minutes).
//   - A slow first engine.ready (the engine copies Electron Studio's settings first) is not a failure: there is no
//     ready timeout.
//   - stop(): host.quit, wait up to 5 s for the engine to exit, then close the job (which kills it if still running).
//   - Nothing here touches OBS outputs; the stream and recording never depend on the engine.
//
// Callbacks run on the supervisor's own threads (stdout reader, supervisor loop). The plugin moves them to the Qt
// thread. Windows only.

#include "engine/backoff.hpp"
#include "engine/host-link.hpp"
#include "engine/host-methods.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace cf {

struct EngineConfig {
	std::filesystem::path engineDir; // <app>\studio-engine: node.exe and app\src\engine\engine-main.js
	std::filesystem::path userData;  // <config root>\studio
	std::filesystem::path logsDir;   // <config root>\logs
	std::filesystem::path wsConfig;  // <config root>\plugin_config\obs-websocket\config.json (read at every start)
	std::filesystem::path hostExe;   // the app's exe
	std::string appVersion;
};

enum class EngineState { Off, Starting, Ready, Restarting, Stopped };

struct EngineStatus {
	EngineState state = EngineState::Off;
	int httpPort = 0; // the engine's page server, once Ready
	std::string text; // what the Studio dock shows meanwhile ("Studio is restarting…"); empty when Ready
	std::uint32_t pid = 0;
};

class EngineLog;
struct EngineInstance;

class Supervisor {
public:
	struct Callbacks {
		std::function<void(const EngineStatus &status)> status;
		// Must answer every request through the Reply (HostMethods does).
		std::function<void(const std::string &method, const nlohmann::json &params, Reply reply)> request;
		// Engine events other than engine.log (engine.ready, dialog.error, ...).
		std::function<void(const std::string &event, const nlohmann::json &data)> event;
		// engine.ready, with that engine's page port (0 when unusable) and token, for the Studio dock's sign-in script
		// (Task 2.7). Called before `event`. Never log the token.
		std::function<void(int httpPort, const std::string &token)> ready;
		// 3 failures in 10 minutes: show `text` without blocking anything.
		std::function<void(const std::string &text)> notice;
	};

	static constexpr std::chrono::milliseconds kQuitGrace{5000};

	// True when engineDir holds node.exe and app\src\engine\engine-main.js.
	static bool filesPresent(const EngineConfig &config);

	Supervisor(EngineConfig config, Callbacks callbacks);
	~Supervisor(); // stop(0): closes the job at once if stop() was not called
	Supervisor(const Supervisor &) = delete;
	Supervisor &operator=(const Supervisor &) = delete;

	void start();
	// host.quit, then up to `grace` for the engine to exit, then the job is closed. Never restarts afterwards.
	void stop(std::chrono::milliseconds grace = kQuitGrace);

	// Bridge events and mic PCM to the running engine; false while none runs (restarting) or when not queued.
	bool sendEvent(const std::string &event, const nlohmann::json &data = nullptr);
	bool sendPcm(float level, const std::int16_t *samples);
	// Task 4.1: a request to the running engine (HostLink::request); `done` runs on the supervisor's threads. False
	// while no engine runs or when it was not sent (then `done` never runs).
	bool request(const std::string &method, const nlohmann::json &params, HostLink::Done done);

	EngineStatus status() const;
	// The running engine's token (the Studio dock gets it through Callbacks::ready); empty while none runs. Never log it.
	std::string token() const;
	// Smoke test: whether process `pid` is in the running engine's job: 1 yes, 0 no, -1 unknown (no engine running, the
	// process cannot be opened).
	int jobHolds(std::uint32_t pid) const;

private:
	void run();
	std::unique_ptr<EngineInstance> launch(bool first);
	void finish(EngineInstance &instance, bool requested);
	void onEngineEvent(EngineInstance &instance, const std::string &event, const nlohmann::json &data);
	void setStatus(EngineState state, int httpPort, std::string text, std::uint32_t pid);
	bool importLikely() const;

	EngineConfig config_;
	Callbacks callbacks_;
	std::unique_ptr<EngineLog> log_;
	Backoff backoff_;
	FailureWindow failures_;

	void *stopEvent_ = nullptr; // HANDLE
	std::atomic<bool> stopRequested_{false};
	std::chrono::milliseconds grace_{kQuitGrace};
	std::thread thread_;

	mutable std::mutex mutex_; // guards current_ and status_
	EngineInstance *current_ = nullptr;
	EngineStatus status_;
};

} // namespace cf
