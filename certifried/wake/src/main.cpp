// certifried-wake.exe, the wake listener (wake-to-open design A, certifried/docs/specs/2026-12-16-wake-to-open-design.md):
// started at Windows sign-in by the Run value "CertiFried Studio wake" (the app's Tools item turns it on), it listens
// for "<lead word>, open the Studio" only while neither Studio runs (and no update of the app is being installed), and
// then starts certifried-studio.exe one folder up (it lives in <app>\bin\64bit\wake\, ruling R17), in that folder,
// with the user's own environment. A Win32 program with no console and no window but a hidden one (class
// CertiFriedWake; WM_CLOSE = quit).
//
//   certifried-wake.exe                 listen (one per Windows session: Local\CertiFriedStudio-Wake)
//   certifried-wake.exe --dry-run       listen, but print and log a hit instead of starting the Studio
//   certifried-wake.exe --file <wav>    spot over a recording, print "hit <seconds> <keyword>" lines, exit 0. Never
//                                       opens the mic, never starts anything, takes no mutex and writes no log file.
//   --model <dir>  the model folder (default <exe dir>\wake-model)   --lead <word>  the lead word (default: wake.json's;
//   --file: "computer")   --threshold <0..1>  --score <0..10>  the spotter's (Task 8 tunes them)
//
// Exit codes: 0 done (or another listener already runs); 1 the command line is wrong; 2 --file could not run (no
// model, no WAV, a WAV that is not 16-bit PCM).

#include "capture.hpp"
#include "listener-rules.hpp"
#include "spotter.hpp"
#include "tray.hpp"
#include "wake-core.hpp"
#include "wake-log.hpp"

#include "../../shared/app-exclusion.hpp"
#include "../../shared/wake-names.hpp"

#include <windows.h>
#include <shellapi.h>
#include <userenv.h>

#include <cstdio>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;
using namespace cfwake;

namespace {

constexpr UINT WM_APP_TRAY = WM_APP + 1;
constexpr UINT WM_APP_HIT = WM_APP + 2;
constexpr UINT WM_APP_MIC = WM_APP + 3;    // lParam: std::wstring * (the mic's name; "" = none), owned by the receiver
constexpr UINT WM_APP_BROKEN = WM_APP + 4; // lParam: std::string * (why the spotter could not start), owned likewise
constexpr UINT_PTR kPollTimer = 1;
constexpr UINT kPollMs = 2000; // Global Constraints: mutex poll 2 s
constexpr std::uintmax_t kWakeJsonMaxBytes = 64 * 1024;
constexpr int kIconResource = 1; // wake.rc

fs::path exeDir()
{
	std::wstring buf(MAX_PATH, L'\0');
	for (;;) {
		const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
		if (n == 0) {
			return {};
		}
		if (n < buf.size()) {
			buf.resize(n);
			return fs::path(buf).parent_path();
		}
		if (buf.size() >= 32768) {
			return {};
		}
		buf.resize(buf.size() * 2);
	}
}

std::vector<std::string> utf8Args()
{
	std::vector<std::string> args;
	int argc = 0;
	LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	if (!argv) {
		return args;
	}
	for (int i = 1; i < argc; ++i) {
		args.push_back(toUtf8(argv[i]));
	}
	LocalFree(argv);
	return args;
}

// A WIN32-subsystem program has no console. --file and --dry-run write to the one they were started from, unless
// their output is already a pipe or a file (a test tool reading it), which the C runtime then uses as it is.
void useParentConsole()
{
	auto missing = [](DWORD which) {
		const HANDLE h = GetStdHandle(which);
		return !h || h == INVALID_HANDLE_VALUE || GetFileType(h) == FILE_TYPE_UNKNOWN;
	};
	const bool out = missing(STD_OUTPUT_HANDLE);
	const bool err = missing(STD_ERROR_HANDLE);
	if ((!out && !err) || !AttachConsole(ATTACH_PARENT_PROCESS)) {
		return;
	}
	FILE *f = nullptr;
	if (out) {
		freopen_s(&f, "CONOUT$", "w", stdout);
	}
	if (err) {
		freopen_s(&f, "CONOUT$", "w", stderr);
	}
}

// --file: the spotter over a recording. stdout gets only the hit lines; everything else goes to stderr.
int runFile(const Options &opt, const fs::path &modelDir)
{
	logTo({}, true);
	fs::path missing;
	if (!modelFilesPresent(modelDir, &missing)) {
		std::fprintf(stderr, "certifried-wake: the speech model is missing %s\n",
			     toUtf8(missing.wstring()).c_str());
		return 2;
	}
	std::vector<float> samples;
	int rate = 0;
	std::string error;
	if (!readWav(fs::path(toWide(opt.file)), &samples, &rate, &error)) {
		std::fprintf(stderr, "certifried-wake: %s\n", error.c_str());
		return 2;
	}
	const auto vocab = BpeVocab::load(modelDir / kModelBpeVocab);
	if (!vocab) {
		std::fprintf(stderr, "certifried-wake: the model's bpe.vocab could not be read\n");
		return 2;
	}
	const std::string lead = opt.lead ? *opt.lead : std::string(kDefaultLeadWord);
	const Keywords keywords = buildKeywords(*vocab, lead, opt.threshold);
	if (keywords.text.empty()) {
		std::fprintf(stderr, "certifried-wake: no keywords can be made from this model's bpe.vocab\n");
		return 2;
	}
	if (keywords.fellBack) {
		std::fprintf(stderr, "certifried-wake: the lead word cannot be used; listening for \"computer\"\n");
	}
	const auto spotter = Spotter::create({modelDir, keywords.text, opt.threshold, opt.score}, &error);
	if (!spotter) {
		std::fprintf(stderr, "certifried-wake: %s\n", error.c_str());
		return 2;
	}
	std::fprintf(stderr, "certifried-wake: %.2f s at %d Hz, lead '%s', threshold %.3f, score %.3f\n",
		     static_cast<double>(samples.size()) / rate, rate, keywords.leadUsed.c_str(), opt.threshold,
		     opt.score);

	const std::size_t chunk = static_cast<std::size_t>(rate) / 10; // 0.1 s
	std::size_t fed = 0;
	std::vector<std::string> hits;
	auto print = [&](double seconds) {
		for (const std::string &h : hits) {
			std::printf("%s\n", hitLine(seconds, h).c_str());
		}
		hits.clear();
	};
	while (fed < samples.size()) {
		const std::size_t n = samples.size() - fed < chunk ? samples.size() - fed : chunk;
		spotter->accept(rate, samples.data() + fed, n, &hits);
		fed += n;
		print(static_cast<double>(fed) / rate);
	}
	spotter->finish(&hits);
	print(static_cast<double>(fed) / rate);
	std::fflush(stdout);
	return 0;
}

struct FileStamp {
	bool exists = false;
	ULONGLONG writeTime = 0;
	ULONGLONG size = 0;
	bool operator==(const FileStamp &o) const
	{
		return exists == o.exists && writeTime == o.writeTime && size == o.size;
	}
};

FileStamp stampOf(const fs::path &file)
{
	FileStamp s;
	WIN32_FILE_ATTRIBUTE_DATA a{};
	if (!file.empty() && GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &a)) {
		s.exists = true;
		s.writeTime = (static_cast<ULONGLONG>(a.ftLastWriteTime.dwHighDateTime) << 32) |
			      a.ftLastWriteTime.dwLowDateTime;
		s.size = (static_cast<ULONGLONG>(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
	}
	return s;
}

std::string readText(const fs::path &file, std::uintmax_t maxBytes)
{
	std::error_code ec;
	const auto size = fs::file_size(file, ec);
	if (ec || size > maxBytes) {
		return {};
	}
	std::ifstream in(file, std::ios::binary);
	std::ostringstream s;
	s << in.rdbuf();
	return s.str();
}

class Listener {
public:
	Listener(HWND window, HICON icon, Options options, fs::path dir, fs::path modelDir)
		: window_(window),
		  opt_(std::move(options)),
		  exeDir_(std::move(dir)),
		  modelDir_(std::move(modelDir)),
		  tray_(window, WM_APP_TRAY, icon)
	{
		const fs::path data = dataFolder();
		if (!data.empty()) {
			wakeJson_ = data / cf_wake_names::kWakeJson;
		}
		fs::path missing;
		if (!modelFilesPresent(modelDir_, &missing)) {
			logLine("cannot listen: the speech model is missing %s", toUtf8(missing.wstring()).c_str());
		} else if (!(vocab_ = BpeVocab::load(modelDir_ / kModelBpeVocab))) {
			logLine("cannot listen: the model's bpe.vocab could not be read");
		}
		reloadWakeFile(true);
		poll();
	}

	void poll()
	{
		if (quitting_) {
			return; // after WM_ENDSESSION the timer may still fire: never reopen the mic
		}
		const ULONGLONG now = GetTickCount64();
		const bool app = cf_exclusion::mutexPresent(cf_exclusion::kAppMutex);
		const bool electron = cf_exclusion::electronStudioRunning();
		// Setup holds it while it installs an update (an elevated Setup's mutex may deny us: that counts as there).
		const bool updating = cf_exclusion::mutexPresent(cf_wake_names::kUpdateMutex);
		if (reloadWakeFile(false) && capture_.running()) {
			capture_.stop(); // reopened below with the changed mic or keywords
			mic_.clear();
		}
		const bool want = shouldListen(app, electron, updating);
		if (want != listening_) {
			logLine(want ? "no Studio runs: listening"
				: updating && !app && !electron
					? "an update of the app is being installed: the mic is closed"
					: "a Studio runs: the mic is closed");
			listening_ = want;
		}
		if (listening_) {
			if (canListen() && !capture_.running()) {
				startCapture();
			}
			tray_.show(tooltip());
		} else {
			if (capture_.running()) {
				capture_.stop();
			}
			mic_.clear();
			tray_.hide();
		}
		if (state_.tick(static_cast<std::int64_t>(now), app) == TickAction::NotifyFailed) {
			logLine("couldn't open CertiFried Studio (it did not start, or did not get going within 30 s)");
			tray_.notifyCouldNotOpen();
		}
	}

	void onHit()
	{
		if (!listening_ || quitting_) {
			return; // a late hit from a mic that is being closed
		}
		logLine("heard the open phrase");
		openStudio();
	}

	void onMic(std::unique_ptr<std::wstring> name)
	{
		if (!capture_.running() || quitting_) {
			return; // a late word from a capture that has been stopped
		}
		mic_ = name ? toUtf8(*name) : std::string();
		if (listening_) {
			tray_.show(tooltip());
		}
	}

	void onBroken(std::unique_ptr<std::string> why)
	{
		capture_.stop(); // the thread has ended; join it
		broken_ = true;
		logLine("cannot listen: %s", why ? why->c_str() : "the spotter could not start");
		if (listening_) {
			tray_.show(tooltip());
		}
	}

	// true: quit.
	bool onTray(WPARAM wParam, LPARAM lParam)
	{
		const TrayCommand command = tray_.onCallback(wParam, lParam);
		// The menu's modal loop dispatches messages: a WM_CLOSE or WM_ENDSESSION may have shut the listener down
		// (and destroyed the window) while it was open. Then the choice is dropped.
		if (quitting_) {
			return false;
		}
		switch (command) {
		case TrayCommand::OpenNow:
			logLine("tray: open the Studio now");
			openStudio();
			return false;
		case TrayCommand::StopUntilSignIn:
			logLine("tray: stop listening until next sign-in");
			return true;
		case TrayCommand::TurnOff:
			turnOff();
			return true;
		case TrayCommand::None:
		default:
			return false;
		}
	}

	void onTaskbarCreated() { tray_.onTaskbarCreated(); }

	// Closes the mic and removes the icon; nothing reopens them afterwards. The object itself lives until the message
	// loop has ended (runListener), so a tray menu still open on the stack never touches freed memory.
	void shutdown()
	{
		quitting_ = true;
		capture_.stop();
		tray_.hide();
	}

private:
	bool canListen() const { return vocab_.has_value() && !keywords_.text.empty() && !broken_; }

	std::string tooltip() const
	{
		return canListen() ? tooltipText(keywords_.leadUsed, mic_, keywords_.fellBack)
				   : std::string(kCannotListen);
	}

	// Reads wake.json when it changed (or `force`) and rebuilds the keywords. True when what the capture uses (the
	// keywords or the mic) changed.
	bool reloadWakeFile(bool force)
	{
		const FileStamp stamp = stampOf(wakeJson_);
		if (!force && stamp == wakeStamp_) {
			return false;
		}
		wakeStamp_ = stamp;
		const WakeFile file =
			parseWakeFile(stamp.exists ? readText(wakeJson_, kWakeJsonMaxBytes) : std::string());
		const std::string lead = opt_.lead ? *opt_.lead : file.leadWord;
		Keywords keywords;
		if (vocab_) {
			keywords = buildKeywords(*vocab_, lead, opt_.threshold);
		}
		const bool changed = force || keywords.text != keywords_.text || file.endpointId != wake_.endpointId;
		if (changed) {
			if (vocab_ && keywords.text.empty()) {
				logLine("cannot listen: not even \"computer\" can be spelled in the model's word pieces");
			} else if (keywords.fellBack) {
				logLine("the lead word in wake.json cannot be used; listening for \"computer\"");
			}
			logLine("mic setting: %s",
				file.endpointId == kDefaultEndpoint ? "the Windows default"
				: file.endpointId == kCommunicationsEndpoint
					? "the Windows default communications device (Studio's voice uses OBS's Default mic)"
					: "the mic Studio's voice uses");
			broken_ = false; // a fresh start for the spotter
		}
		wake_ = file;
		keywords_ = keywords;
		return changed;
	}

	void startCapture()
	{
		const HWND w = window_;
		CaptureEvents events;
		events.onHit = [w] {
			PostMessageW(w, WM_APP_HIT, 0, 0);
		};
		events.onMic = [w](const std::wstring &name) {
			auto *p = new std::wstring(name);
			if (!PostMessageW(w, WM_APP_MIC, 0, reinterpret_cast<LPARAM>(p))) {
				delete p;
			}
		};
		events.onBroken = [w](const std::string &why) {
			auto *p = new std::string(why);
			if (!PostMessageW(w, WM_APP_BROKEN, 0, reinterpret_cast<LPARAM>(p))) {
				delete p;
			}
		};
		capture_.start(wake_.endpointId, SpotterConfig{modelDir_, keywords_.text, opt_.threshold, opt_.score},
			       std::move(events));
	}

	// A hit, or the tray's "Open the Studio now".
	void openStudio()
	{
		const ULONGLONG now = GetTickCount64();
		if (state_.onHit(static_cast<std::int64_t>(now)) == HitAction::Ignore) {
			logLine("not opening the Studio again: it was opened less than 15 s ago");
			return;
		}
		const fs::path exe = studioExeFor(exeDir_);
		if (opt_.dryRun) {
			std::printf("dry run: would open %s\n", toUtf8(exe.wstring()).c_str());
			std::fflush(stdout);
			logLine("dry run: would open the Studio");
			return;
		}
		state_.onLaunchResult(launch(exe), static_cast<std::int64_t>(now));
	}

	// Started as the listener runs (from the Run value: not elevated), inheriting no handles, in its own folder, with
	// the user's own environment: the listener may have been started by the app (the Tools switch), whose environment
	// it inherited, and that must not reach every app it opens (final review, R17).
	bool launch(const fs::path &exe)
	{
		std::error_code ec;
		if (!fs::is_regular_file(exe, ec)) {
			logLine("couldn't open CertiFried Studio: %s is not there", toUtf8(exe.wstring()).c_str());
			return false;
		}
		std::wstring commandLine = L"\"" + exe.wstring() + L"\"";
		const fs::path workDir = exe.parent_path();
		STARTUPINFOW si{};
		si.cb = sizeof(si);
		PROCESS_INFORMATION pi{};
		void *environment = userEnvironment();
		const BOOL started = CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
						    environment ? CREATE_UNICODE_ENVIRONMENT : 0, environment,
						    workDir.c_str(), &si, &pi);
		const DWORD error = started ? ERROR_SUCCESS : GetLastError();
		if (environment) {
			DestroyEnvironmentBlock(environment);
		}
		if (!started) {
			logLine("couldn't open CertiFried Studio: starting it failed (error %lu)", error);
			return false;
		}
		logLine("opened the Studio (pid %lu)", pi.dwProcessId);
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		return true;
	}

	// The user's default environment (Windows' own for this user, not the one this process inherited), for
	// CreateProcessW with CREATE_UNICODE_ENVIRONMENT; DestroyEnvironmentBlock frees it. nullptr (logged): the
	// inherited one is used instead.
	static void *userEnvironment()
	{
		HANDLE token = nullptr;
		void *environment = nullptr;
		DWORD error = ERROR_SUCCESS;
		if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_IMPERSONATE | TOKEN_DUPLICATE, &token)) {
			error = GetLastError();
		} else {
			if (!CreateEnvironmentBlock(&environment, token, FALSE)) {
				error = GetLastError();
				environment = nullptr;
			}
			CloseHandle(token);
		}
		if (!environment) {
			logLine("the user's own environment could not be made (error %lu); the Studio gets the listener's",
				error);
		}
		return environment;
	}

	// The tray's "Turn off": the same switch as the app's Tools item (plan ruling P3), then quit.
	void turnOff()
	{
		const LSTATUS st =
			RegDeleteKeyValueW(HKEY_CURRENT_USER, cf_wake_names::kRunKey, cf_wake_names::kRunValue);
		if (st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND) {
			logLine("tray: turned off (no longer starts at sign-in)");
		} else {
			logLine("tray: turn off: the sign-in entry could not be removed (error %ld)",
				static_cast<long>(st));
		}
	}

	HWND window_;
	Options opt_;
	fs::path exeDir_;
	fs::path modelDir_;
	fs::path wakeJson_;
	FileStamp wakeStamp_;
	WakeFile wake_;
	std::optional<BpeVocab> vocab_;
	Keywords keywords_;
	bool broken_ = false;
	bool listening_ = false;
	bool quitting_ = false;
	std::string mic_;
	WakeState state_;
	Capture capture_;
	Tray tray_;
};

struct WindowSetup {
	HICON icon;
	Options options;
	fs::path exeDir;
	fs::path modelDir;
	Listener *listener = nullptr; // made in WM_CREATE, deleted by runListener after the message loop
};

UINT g_taskbarCreated = 0;

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	auto *listener = reinterpret_cast<Listener *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
	switch (msg) {
	case WM_CREATE: {
		auto *setup = static_cast<WindowSetup *>(reinterpret_cast<CREATESTRUCTW *>(lParam)->lpCreateParams);
		listener = new Listener(hwnd, setup->icon, setup->options, setup->exeDir, setup->modelDir);
		setup->listener = listener;
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(listener));
		SetTimer(hwnd, kPollTimer, kPollMs, nullptr);
		return 0;
	}
	case WM_TIMER:
		if (listener && wParam == kPollTimer) {
			listener->poll();
		}
		return 0;
	case WM_APP_HIT:
		if (listener) {
			listener->onHit();
		}
		return 0;
	case WM_APP_MIC: {
		std::unique_ptr<std::wstring> name(reinterpret_cast<std::wstring *>(lParam));
		if (listener) {
			listener->onMic(std::move(name));
		}
		return 0;
	}
	case WM_APP_BROKEN: {
		std::unique_ptr<std::string> why(reinterpret_cast<std::string *>(lParam));
		if (listener) {
			listener->onBroken(std::move(why));
		}
		return 0;
	}
	case WM_APP_TRAY:
		if (listener && listener->onTray(wParam, lParam)) {
			DestroyWindow(hwnd);
		}
		return 0;
	case WM_QUERYENDSESSION:
		return TRUE;
	case WM_ENDSESSION:
		if (wParam && listener) {
			logLine("Windows is signing out or shutting down");
			listener->shutdown();
		}
		return 0;
	case WM_CLOSE: // the app's switch, the installer and the updater ask politely
		logLine("asked to quit");
		DestroyWindow(hwnd);
		return 0;
	case WM_DESTROY:
		KillTimer(hwnd, kPollTimer);
		if (listener) {
			listener->shutdown(); // deleted after the message loop (a tray menu may still be on the stack)
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
		}
		PostQuitMessage(0);
		return 0;
	default:
		if (g_taskbarCreated != 0 && msg == g_taskbarCreated && listener) {
			listener->onTaskbarCreated();
			return 0;
		}
		return DefWindowProcW(hwnd, msg, wParam, lParam);
	}
}

int runListener(HINSTANCE instance, const Options &opt, const fs::path &dir, const fs::path &modelDir)
{
	HANDLE mutex = CreateMutexW(nullptr, FALSE, cf_wake_names::kMutex);
	if (!mutex) {
		return 1;
	}
	if (GetLastError() == ERROR_ALREADY_EXISTS) {
		if (opt.dryRun) {
			std::fprintf(stderr, "certifried-wake: a listener already runs in this Windows session\n");
		}
		CloseHandle(mutex);
		return 0;
	}
	const fs::path data = dataFolder();
	logTo(data.empty() ? fs::path() : data / cf_wake_names::kLogFolder / cf_wake_names::kLogFile, opt.dryRun);
	logLine("listener started%s", opt.dryRun ? " (dry run: a hit starts nothing)" : "");

	g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
	WNDCLASSEXW wc{};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = windowProc;
	wc.hInstance = instance;
	wc.lpszClassName = cf_wake_names::kWindowClass;
	const HICON icon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(kIconResource), IMAGE_ICON,
							 GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
							 LR_DEFAULTCOLOR));
	wc.hIcon = icon;
	int exitCode = 0;
	if (!RegisterClassExW(&wc)) {
		logLine("the listener's window could not be made (error %lu)", GetLastError());
		exitCode = 1;
	} else {
		WindowSetup setup{icon, opt, dir, modelDir};
		// A hidden top-level window (never shown): it gets the tray's messages and Explorer's TaskbarCreated.
		const HWND hwnd = CreateWindowExW(0, cf_wake_names::kWindowClass, L"CertiFried Studio wake listener",
						  WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, instance, &setup);
		if (!hwnd) {
			logLine("the listener's window could not be made (error %lu)", GetLastError());
			exitCode = 1;
		} else {
			MSG m;
			while (GetMessageW(&m, nullptr, 0, 0) > 0) {
				TranslateMessage(&m);
				DispatchMessageW(&m);
			}
		}
		if (setup.listener) {
			setup.listener->shutdown();
			delete setup.listener;
		}
	}
	logLine("listener stopped");
	if (icon) {
		DestroyIcon(icon);
	}
	CloseHandle(mutex);
	return exitCode;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); // a crisp tray menu
	const Options opt = parseOptions(utf8Args());
	if (opt.mode == RunMode::File || opt.dryRun || !opt.error.empty()) {
		useParentConsole();
	}
	if (!opt.error.empty()) {
		std::fprintf(stderr,
			     "certifried-wake: %s\n"
			     "usage: certifried-wake [--dry-run] [--lead <word>] [--model <dir>] [--threshold <0..1>] "
			     "[--score <0..10>]\n"
			     "       certifried-wake --file <wav> [--lead <word>] [--model <dir>] [--threshold <0..1>] "
			     "[--score <0..10>]\n",
			     opt.error.c_str());
		return 1;
	}
	const fs::path dir = exeDir();
	const fs::path modelDir = opt.modelDir.empty() ? dir / L"wake-model" : fs::path(toWide(opt.modelDir));
	if (opt.mode == RunMode::File) {
		return runFile(opt, modelDir);
	}
	return runListener(instance, opt, dir, modelDir);
}
