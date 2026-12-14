#include "firstrun/import-files.hpp"

#include "services/ws-config.hpp" // writeFileAtomically

#include <algorithm>
#include <chrono>
#include <system_error>

namespace cf::firstrun {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kMaxIniBytes = 1024 * 1024;
constexpr std::size_t kMaxCollectionBytes = 64 * 1024 * 1024;
constexpr std::uint64_t kMaxDllBytes = 1024ull * 1024 * 1024;
constexpr std::size_t kMaxCollections = 1024;

std::wstring w(const std::string &s)
{
	return fromUtf8(s);
}

// \\?\ form for the few calls that may meet a path over 260 characters (folder removal).
std::wstring longPath(const fs::path &p)
{
	const std::wstring s = p.wstring();
	if (s.rfind(L"\\\\?\\", 0) == 0) {
		return s;
	}
	if (s.rfind(L"\\\\", 0) == 0) {
		return L"\\\\?\\UNC\\" + s.substr(2);
	}
	return L"\\\\?\\" + s;
}

bool isRealDirectory(const fs::path &p)
{
	const DWORD a = GetFileAttributesW(p.c_str());
	return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) && !(a & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool isRegularFile(const fs::path &p)
{
	const DWORD a = GetFileAttributesW(p.c_str());
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

void removeTree(const fs::path &p)
{
	std::error_code ec;
	fs::remove_all(fs::path(longPath(p)), ec);
}

std::vector<std::wstring> wide(const std::vector<std::string> &items)
{
	std::vector<std::wstring> out;
	for (const std::string &s : items) {
		out.push_back(w(s));
	}
	return out;
}

int robocopyTree(const fs::path &src, const fs::path &dst, const std::vector<std::wstring> &excludes)
{
	return runRobocopy(robocopyArgs(src.wstring(), dst.wstring(), excludes));
}

} // namespace

int runRobocopy(const std::wstring &args, DWORD timeoutMs)
{
	wchar_t sys[MAX_PATH];
	const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
	if (n == 0 || n >= MAX_PATH) {
		return -1;
	}
	const std::wstring exe = std::wstring(sys, n) + L"\\robocopy.exe";
	std::wstring cmd = L"\"" + exe + L"\" " + args;
	std::vector<wchar_t> buf(cmd.begin(), cmd.end());
	buf.push_back(L'\0');
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi{};
	// No window and no inherited handle (the app's sockets and files stay its own); the system folder as working folder.
	if (!CreateProcessW(exe.c_str(), buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, sys, &si, &pi)) {
		return -1;
	}
	CloseHandle(pi.hThread);
	int result = -1;
	if (WaitForSingleObject(pi.hProcess, timeoutMs) == WAIT_OBJECT_0) {
		DWORD code = 16;
		if (GetExitCodeProcess(pi.hProcess, &code)) {
			result = static_cast<int>(code);
		}
	} else {
		TerminateProcess(pi.hProcess, 16);
		WaitForSingleObject(pi.hProcess, 5000);
	}
	CloseHandle(pi.hProcess);
	return result;
}

std::vector<ListedEntry> listDirectory(const fs::path &dir)
{
	std::vector<ListedEntry> out;
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileExW((dir / L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
	if (h == INVALID_HANDLE_VALUE) {
		return out;
	}
	do {
		const std::wstring name = fd.cFileName;
		if (name == L"." || name == L"..") {
			continue;
		}
		out.push_back({name, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0});
	} while (out.size() < kMaxListing && FindNextFileW(h, &fd));
	FindClose(h);
	return out;
}

std::optional<std::string> readFileCapped(const fs::path &file, std::size_t maxBytes)
{
	HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
			       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		return std::nullopt;
	}
	std::optional<std::string> out;
	LARGE_INTEGER size{};
	if (GetFileSizeEx(h, &size) && size.QuadPart >= 0 && static_cast<std::uint64_t>(size.QuadPart) <= maxBytes) {
		std::string data(static_cast<std::size_t>(size.QuadPart), '\0');
		std::size_t done = 0;
		bool ok = true;
		while (ok && done < data.size()) {
			DWORD n = 0;
			ok = ReadFile(h, data.data() + done, static_cast<DWORD>(std::min<std::size_t>(data.size() - done, 1 << 20)),
				      &n, nullptr) &&
			     n > 0;
			done += n;
		}
		if (ok) {
			out = std::move(data);
		}
	}
	CloseHandle(h);
	return out;
}

bool isObsModuleFile(const fs::path &dll)
{
	HANDLE h = CreateFileW(dll.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
			       FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		return false;
	}
	LARGE_INTEGER size{};
	bool result = false;
	if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && static_cast<std::uint64_t>(size.QuadPart) <= kMaxDllBytes) {
		const ReadAt read = [h](std::uint64_t offset, void *out, std::size_t n) {
			LARGE_INTEGER at{};
			at.QuadPart = static_cast<LONGLONG>(offset);
			if (!SetFilePointerEx(h, at, nullptr, FILE_BEGIN)) {
				return false;
			}
			DWORD got = 0;
			return n <= 0xFFFFFFFFu && ReadFile(h, out, static_cast<DWORD>(n), &got, nullptr) && got == n;
		};
		try {
			result = peExportsSymbol(read, static_cast<std::uint64_t>(size.QuadPart), "obs_module_load");
		} catch (...) {
			result = false;
		}
	}
	CloseHandle(h);
	return result;
}

// ---------------------------------------------------------------- the backup

BackupResult backupConfigRoot(const fs::path &configRoot, const std::tm &now)
{
	BackupResult r;
	if (!isRealDirectory(configRoot)) {
		r.ok = true; // nothing to back up yet
		return r;
	}
	const fs::path backups = configRoot / L"backups";
	std::error_code ec;
	fs::create_directories(backups, ec);
	if (!isRealDirectory(backups)) {
		return r;
	}
	std::vector<std::string> existing;
	for (const ListedEntry &e : listDirectory(backups)) {
		existing.push_back(toUtf8(e.name));
	}
	r.name = backupName(backupStamp(now), existing);
	const fs::path dst = backups / w(r.name);

	const fs::path browser = configRoot / L"plugin_config" / L"obs-browser";
	const fs::path voice = configRoot / L"studio" / L"voice";
	std::vector<std::wstring> excludes = {
		backups.wstring(),
		(configRoot / L"updates").wstring(),
		(configRoot / L"logs").wstring(),
		(configRoot / L"crashes").wstring(),
		(configRoot / L"profiler_data").wstring(),
		(configRoot / L"plugin_config" / L"certifried-bridge" / L"pending").wstring(),
		browser.wstring(),
		(voice / L"models").wstring(),
		(configRoot / L"studio" / L"logs").wstring(),
	};
	for (const ListedEntry &e : listDirectory(voice)) {
		if (e.directory && e.name.rfind(L"cuda-", 0) == 0) {
			excludes.push_back((voice / e.name).wstring());
		}
	}
	if (!robocopyOk(robocopyTree(configRoot, dst, excludes))) {
		removeTree(dst);
		r.name.clear();
		return r;
	}
	if (isRealDirectory(browser) && !robocopyOk(robocopyTree(browser, dst / L"plugin_config" / L"obs-browser",
							       wide(browserCacheDirs())))) {
		r.browserPartial = true; // the app's own browser holds some of its files open
	}
	r.ok = true;
	std::vector<std::string> names;
	for (const ListedEntry &e : listDirectory(backups)) {
		if (e.directory && isRealDirectory(backups / e.name)) {
			names.push_back(toUtf8(e.name));
		}
	}
	for (const std::string &old : backupsToPrune(names, kKeepBackups)) {
		if (old == r.name) {
			continue;
		}
		removeTree(backups / w(old));
		r.pruned.push_back(old);
	}
	return r;
}

// ---------------------------------------------------------------- OBS Studio's settings

SettingsCopy copyObsSettings(const fs::path &stockDir, const fs::path &configRoot)
{
	SettingsCopy r;
	std::error_code ec;
	fs::create_directories(configRoot, ec);
	bool basicOk = false, scriptsOk = false;
	const std::wstring browser = (stockDir / L"plugin_config" / L"obs-browser").wstring();
	for (const std::string &dir : obsImportDirs()) {
		const fs::path src = stockDir / w(dir);
		if (!isRealDirectory(src)) {
			continue;
		}
		std::vector<std::wstring> excludes;
		if (dir == "plugin_config") {
			excludes.push_back(browser); // copied on its own, without caches, at the next start
		}
		const bool ok = robocopyOk(robocopyTree(src, configRoot / w(dir), excludes));
		if (!ok) {
			r.ok = false;
			r.failed.push_back(dir);
		}
		basicOk |= ok && dir == "basic";
		scriptsOk |= ok && dir == "scripts";
	}
	for (const std::string &file : obsImportFiles()) {
		const fs::path src = stockDir / w(file);
		if (!isRegularFile(src)) {
			continue;
		}
		if (!CopyFileW(src.c_str(), (configRoot / w(file)).c_str(), FALSE)) {
			r.ok = false;
			r.failed.push_back(file);
		}
	}
	if (!basicOk || !scriptsOk) {
		return r;
	}
	// The installer's PointScriptsAtCopy: only the collections this copy brought (the top-level *.json files of OBS
	// Studio's basic\scenes), each rewritten only when a path changed.
	const std::string oldPrefix = scriptsPrefix(stockDir.wstring());
	const std::string newPrefix = scriptsPrefix(configRoot.wstring());
	if (oldPrefix.size() <= 10 || newPrefix.size() <= 10) {
		return r; // a path that is not UTF-8 clean
	}
	std::size_t seen = 0;
	for (const ListedEntry &e : listDirectory(stockDir / L"basic" / L"scenes")) {
		if (e.directory || e.name.size() <= 5 || _wcsicmp(e.name.c_str() + e.name.size() - 5, L".json") != 0 ||
		    ++seen > kMaxCollections) {
			continue;
		}
		const fs::path copied = configRoot / L"basic" / L"scenes" / e.name;
		const auto text = readFileCapped(copied, kMaxCollectionBytes);
		if (!text) {
			continue;
		}
		const ScriptPoint p = pointScriptsAtCopy(*text, oldPrefix, newPrefix);
		r.scriptsLeftAlone += p.leftAlone;
		if (p.changed > 0) {
			if (writeFileAtomically(copied, p.text)) {
				r.scriptsChanged += p.changed;
			} else {
				r.failed.push_back("basic\\scenes\\" + toUtf8(e.name) + " (script paths)");
			}
		}
	}
	return r;
}

bool copyBrowserProfile(const fs::path &stockDir, const fs::path &configRoot)
{
	const fs::path src = stockDir / L"plugin_config" / L"obs-browser";
	if (!isRealDirectory(src)) {
		return true;
	}
	return robocopyOk(robocopyTree(src, configRoot / L"plugin_config" / L"obs-browser", wide(browserCacheDirs())));
}

// ---------------------------------------------------------------- plugins

bool folderWritable(const fs::path &dir)
{
	fs::path at = dir;
	for (int i = 0; i < 32 && !at.empty() && !isRealDirectory(at); ++i) {
		const fs::path parent = at.parent_path();
		if (parent == at) {
			return false;
		}
		at = parent;
	}
	if (at.empty() || !isRealDirectory(at)) {
		return false;
	}
	const fs::path probe = at / (L"cf-write-check-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
				     std::to_wstring(GetTickCount64()));
	if (!CreateDirectoryW(probe.c_str(), nullptr)) {
		return false;
	}
	RemoveDirectoryW(probe.c_str());
	return true;
}

PluginCopyStatus copyPlugin(const fs::path &stockProgramDir, const std::wstring &name, const fs::path &target,
			    bool portable)
{
	if (!safePluginName(name)) {
		return PluginCopyStatus::Failed;
	}
	const fs::path dll = stockProgramDir / L"obs-plugins" / L"64bit" / (name + L".dll");
	if (!isRegularFile(dll) || !isObsModuleFile(dll)) {
		return PluginCopyStatus::Failed;
	}
	std::error_code ec;
	fs::create_directories(target, ec);
	const fs::path own = target / name;
	if (!CreateDirectoryW(own.c_str(), nullptr)) {
		return GetLastError() == ERROR_ALREADY_EXISTS ? PluginCopyStatus::AlreadyThere : PluginCopyStatus::Failed;
	}
	// From here on the folder is ours: a failure removes it again.
	const fs::path bin(pluginBinaryDir(own.parent_path().wstring(), name, portable));
	fs::create_directories(bin, ec);
	bool ok = !ec && CopyFileW(dll.c_str(), (bin / (name + L".dll")).c_str(), TRUE);
	const fs::path data = stockProgramDir / L"data" / L"obs-plugins" / name;
	if (ok && isRealDirectory(data)) {
		ok = robocopyOk(robocopyTree(data, own / L"data", {}));
	}
	if (!ok) {
		removeTree(own);
		return PluginCopyStatus::Failed;
	}
	return PluginCopyStatus::Copied;
}

static std::wstring robocopyExe()
{
	wchar_t sys[MAX_PATH];
	const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
	return n == 0 || n >= MAX_PATH ? std::wstring() : std::wstring(sys, n) + L"\\robocopy.exe";
}

ElevatedRun runElevated(const std::wstring &exe, const std::wstring &args, const ShellLaunch &launch, HWND owner)
{
	ElevatedRun r;
	SHELLEXECUTEINFOW sei{};
	sei.cbSize = sizeof(sei);
	sei.hwnd = owner;
	sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
	sei.lpVerb = L"runas";
	sei.lpFile = exe.c_str();
	sei.lpParameters = args.c_str();
	sei.nShow = SW_HIDE;
	DWORD error = 0;
	const bool started = launch ? launch(sei, error) : [&]() {
		const bool ok = ShellExecuteExW(&sei) != FALSE;
		error = ok ? 0 : GetLastError();
		return ok;
	}();
	if (!started) {
		r.error = error ? error : ERROR_GEN_FAILURE;
		return r;
	}
	r.started = true;
	if (sei.hProcess) {
		if (WaitForSingleObject(sei.hProcess, kRobocopyTimeoutMs) == WAIT_OBJECT_0) {
			DWORD code = 16;
			if (GetExitCodeProcess(sei.hProcess, &code)) {
				r.exitCode = static_cast<int>(code);
			}
		} else {
			TerminateProcess(sei.hProcess, 16); // our own helper, past its deadline
		}
		CloseHandle(sei.hProcess);
	}
	return r;
}

ElevatedCopy copyPluginsElevated(const fs::path &stockProgramDir, const std::vector<std::wstring> &names,
				 const fs::path &target, const ElevatedRunner &runner, std::vector<std::wstring> *copied)
{
	if (copied) {
		copied->clear();
	}
	const std::wstring exe = robocopyExe();
	std::error_code ec;
	const fs::path temp = fs::temp_directory_path(ec);
	if (exe.empty() || ec || !runner || names.empty()) {
		return ElevatedCopy::Failed;
	}
	const fs::path staging = temp / (L"cf-plugin-copy-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
					 std::to_wstring(GetTickCount64()));
	if (!CreateDirectoryW(staging.c_str(), nullptr)) {
		return ElevatedCopy::Failed;
	}
	std::vector<std::wstring> staged;
	for (const std::wstring &name : names) {
		if (copyPlugin(stockProgramDir, name, staging, false) == PluginCopyStatus::Copied) {
			staged.push_back(name);
		}
	}
	ElevatedCopy result = ElevatedCopy::Failed;
	if (!staged.empty()) {
		const ElevatedRun run = runner(exe, elevatedCopyArgs(staging.wstring(), target.wstring()));
		if (!run.started) {
			result = run.error == ERROR_CANCELLED ? ElevatedCopy::Declined : ElevatedCopy::Failed;
		} else {
			std::size_t there = 0;
			for (const std::wstring &name : staged) {
				if (isRegularFile(fs::path(pluginBinaryDir(target.wstring(), name, false)) / (name + L".dll"))) {
					++there;
					if (copied) {
						copied->push_back(name);
					}
				}
			}
			result = there == 0                ? ElevatedCopy::Failed
				 : there == names.size() ? ElevatedCopy::Copied
							 : ElevatedCopy::Partial;
		}
	}
	removeTree(staging);
	return result;
}

// ---------------------------------------------------------------- profile files

bool applyIniChanges(const fs::path &iniFile, const std::vector<ConfigChange> &changes)
{
	auto text = readFileCapped(iniFile, kMaxIniBytes);
	if (!text) {
		return false;
	}
	for (const ConfigChange &c : changes) {
		*text = iniSet(*text, c.section, c.key, c.value);
	}
	return writeFileAtomically(iniFile, *text);
}

bool applyStreamBitrate(const fs::path &jsonFile, std::uint32_t kbps)
{
	std::string text;
	if (isRegularFile(jsonFile)) {
		auto read = readFileCapped(jsonFile, kMaxIniBytes);
		if (!read) {
			return false;
		}
		text = std::move(*read);
	}
	const auto next = withStreamBitrate(text, kbps);
	return next && writeFileAtomically(jsonFile, *next);
}

// ---------------------------------------------------------------- the plan at close

CloseResult applyPlanAtClose(const PendingPlan &plan, const fs::path &stockDir, const fs::path &configRoot,
			     const std::vector<std::string> &registeredEncoders)
{
	CloseResult r;
	if (plan.copySettings) {
		if (!isRealDirectory(stockDir)) {
			r.lines.push_back("OBS Studio's settings folder was gone, so nothing was copied from it.");
		} else {
			const SettingsCopy c = copyObsSettings(stockDir, configRoot);
			r.copied = true;
			r.browserPending = isRealDirectory(stockDir / L"plugin_config" / L"obs-browser");
			if (c.ok) {
				r.lines.push_back("Your OBS Studio scenes, profiles, plugin settings and scripts were copied. "
						  "OBS Studio itself was not changed.");
			} else {
				std::string items;
				for (const std::string &f : c.failed) {
					items += (items.empty() ? "" : ", ") + f;
				}
				r.lines.push_back("Some OBS Studio settings could not be copied (" + items +
						  "). The rest was copied; OBS Studio itself was not changed.");
			}
			if (c.scriptsLeftAlone > 0) {
				r.lines.push_back(std::to_string(c.scriptsLeftAlone) +
						  " script(s) in your scenes load from outside OBS Studio's scripts folder "
						  "(for example from its install folder). They keep loading from there, so they "
						  "stop working if those files are removed.");
			}
		}
	}
	if (!plan.applyTier && !plan.hybridMp4) {
		return r;
	}
	const std::string userIni = readFileCapped(configRoot / L"user.ini", kMaxIniBytes).value_or("");
	const std::string globalIni = readFileCapped(configRoot / L"global.ini", kMaxIniBytes).value_or("");
	const auto profileDir = currentProfileDir(userIni, globalIni);
	const fs::path profile = profileDir ? configRoot / L"basic" / L"profiles" / w(*profileDir) : fs::path();
	const auto ini = profileDir ? readFileCapped(profile / L"basic.ini", kMaxIniBytes) : std::nullopt;
	if (!ini) {
		r.lines.push_back("The profile CertiFried Studio opens next could not be found, so its settings were not "
				  "changed.");
		return r;
	}
	std::vector<ConfigChange> changes;
	if (plan.hybridMp4) {
		if (const auto key = plainMp4RecordingKey(*ini)) {
			changes.push_back({key->section, key->key, kHybridMp4});
		}
	}
	bool advancedBitrate = false;
	TierVideo video;
	if (plan.applyTier && plan.recommendation) {
		const bool advanced = advancedOutputMode(*ini);
		std::string encoderId;
		if (advanced) {
			for (const std::string &id : advancedEncoderIds(plan.recommendation->encoder)) {
				if (std::find(registeredEncoders.begin(), registeredEncoders.end(), id) !=
				    registeredEncoders.end()) {
					encoderId = id;
					break;
				}
			}
			advancedBitrate = !encoderId.empty();
		}
		// Controller ruling (Task 4.4a): an imported profile keeps its canvas (its scenes are not rescaled) unless the
		// person ticked "Also shrink the canvas"; the canvas as it is now, after the copy.
		video = tierVideo(*plan.recommendation, plan.keepCanvas, profileCanvas(*ini), plan.shrinkCanvas);
		for (const ConfigChange &c : tierChanges(*plan.recommendation, video, advanced, encoderId)) {
			changes.push_back(c);
		}
	}
	const bool hadMp4 = std::any_of(changes.begin(), changes.end(),
					[](const ConfigChange &c) { return c.key == "RecFormat2"; });
	if (changes.empty()) {
		return r;
	}
	if (!applyIniChanges(profile / L"basic.ini", changes)) {
		r.lines.push_back("The profile's settings could not be saved, so they were not changed.");
		return r;
	}
	if (advancedBitrate && !applyStreamBitrate(profile / L"streamEncoder.json", plan.recommendation->bitrateKbps)) {
		r.lines.push_back("The stream bitrate could not be saved; set it in Settings > Output.");
	}
	if (hadMp4) {
		r.lines.push_back("Recordings now use hybrid MP4, which survives a crash or a forced restart.");
	}
	if (plan.applyTier) {
		r.lines.push_back("The best settings for this PC were applied to the profile \"" + *profileDir + "\".");
		const auto size = [](const VideoSize &v) { return std::to_string(v.w) + "x" + std::to_string(v.h); };
		if (video.setCanvas) {
			r.lines.push_back("Its canvas is now " + size(video.canvas) + " and its output " + size(video.output) +
					  ".");
		} else if (video.setOutput) {
			const auto kept = profileCanvas(*ini);
			r.lines.push_back("Its canvas stays " + (kept ? size(*kept) : std::string("as it was")) +
					  ", so your scenes keep their layout; the output (what you stream and record) "
					  "is now " +
					  size(video.output) + ".");
		}
	}
	return r;
}

// ---------------------------------------------------------------- first-run.json

bool setupCopiedObs(const fs::path &configRoot)
{
	return isRegularFile(configRoot / L"plugin_config" / L"certifried-bridge" / L"setup-copied-obs");
}

bool firstRunDone(const fs::path &configRoot)
{
	return isRegularFile(configRoot / L"plugin_config" / L"certifried-bridge" / L"first-run.done");
}

bool markFirstRunDone(const fs::path &configRoot)
{
	return writeFileAtomically(configRoot / L"plugin_config" / L"certifried-bridge" / L"first-run.done",
				   "The first-run wizard ran for this settings folder.\r\n");
}

fs::path nextStartFile(const fs::path &configRoot)
{
	return configRoot / L"plugin_config" / L"certifried-bridge" / L"first-run.json";
}

std::optional<NextStart> readNextStart(const fs::path &configRoot)
{
	const auto text = readFileCapped(nextStartFile(configRoot), 1024 * 1024);
	if (!text) {
		return std::nullopt;
	}
	return parseNextStart(*text);
}

bool writeNextStart(const fs::path &configRoot, const NextStart &n)
{
	return writeFileAtomically(nextStartFile(configRoot), nextStartJson(n));
}

bool removeNextStart(const fs::path &configRoot)
{
	const fs::path f = nextStartFile(configRoot);
	return DeleteFileW(f.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

} // namespace cf::firstrun
