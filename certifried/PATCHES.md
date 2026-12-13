# Upstream patches

Changes made to OBS Studio files (33.0.3) that are committed in this repository.

Every other upstream change (rebranding, renames, asset swaps) is applied at build time by `certifried/build/rebrand.mjs` and is never committed.

| id | file | change | why |
|----|------|--------|-----|
| P1 | .gitignore | Added `!/certifried` to the allow-list block | OBS's .gitignore ignores all top-level folders not allow-listed |

## Build-time rebrand rules (`certifried/build/rebrand-rules.json`, not committed to upstream files)

Applied by `node certifried/build/rebrand.mjs --apply` before the build. `--check` reports each rule as `pending` (upstream text found the expected number of times), `applied`, or `mismatch`. A mismatch exits with code 2 and writes nothing. Counts are exact for tag 33.0.3.

Count-based rules (e.g. C01) cannot tell a config literal from another literal; any upstream bump touching OBSApp.cpp needs a manual diff review of the affected lines.

`App()->GetVersionString()` itself is unchanged, so the log's first line still reads `OBS 33.0.3 (64-bit, windows)` (the libobs version); the bridge logs `[certifried-bridge] loaded <full version>`.

| id | file | change | why |
|----|------|--------|-----|
| R01 | cmake/common/bootstrap.cmake | `OBS_PRODUCT_NAME` → "CertiFried Studio" | product name in version resources |
| R02 | cmake/common/bootstrap.cmake | `OBS_COMPANY_NAME` → "CertiFried" | company name in version resources |
| R03 | cmake/common/bootstrap.cmake | `OBS_WEBSITE` → https://github.com/xXDeath420Xx/certifried-studio-app | our repository is the product website |
| R04 | cmake/common/bootstrap.cmake | `OBS_COMMENTS` → "Free streaming and recording app" | product description |
| R05 | cmake/common/bootstrap.cmake | `OBS_LEGAL_COPYRIGHT` → "(C) Lain Bailey and OBS contributors; (C) CertiFried contributors" | keeps upstream copyright and adds ours |
| R06 | frontend/CMakeLists.txt | Windows `OUTPUT_NAME` obs64 → certifried-studio | executable is certifried-studio.exe |
| R07 | CMakeLists.txt | adds `add_subdirectory(certifried/plugins)` after `add_subdirectory(plugins)` | builds our plugin (Task 7) |
| R08 | frontend/obs-main.cpp | `opt_disable_updater` defaults to true | OBS's updater must never contact obsproject.com; Check for Updates and Repair are greyed out |
| R09 | frontend/widgets/OBSBasic.cpp | title `"OBS "` → `"CertiFried Studio "` | window title |
| R10 | frontend/widgets/OBSBasic.cpp | title `"Studio "` → `"(Studio Mode) "` | window title in Studio Mode, now that "Studio" is part of the name |
| R11 | frontend/widgets/OBSBasic_SysTray.cpp | tray tooltip → "CertiFried Studio" | tray tooltip is hard-coded, not a locale key |
| R12 | frontend/widgets/OBSBasic_SysTray.cpp | tray balloon `showMessage("OBS Studio",` → `showMessage("CertiFried Studio",` | title of tray notifications (e.g. when minimised to tray) |
| R13 | frontend/cmake/os-windows.cmake | `target_compile_definitions(obs-studio PRIVATE PSAPI_VERSION=2)` gets `CF_APP_VERSION="${OBS_VERSION}"` | the frontend's own full version, `<upstream>-cf.<n>` from `OBS_VERSION_OVERRIDE`. `obs_get_version_string()` comes from the official, unmodified obs.dll and says only `33.0.3` |
| R14 | frontend/widgets/OBSBasic.cpp | title `name << App()->GetVersionString(false);` → `name << CF_APP_VERSION;` | the window title shows the full version, e.g. `CertiFried Studio 33.0.3-cf.33 - Profile: … - Scenes: …` (plan Task 11 step 1, ruling R29 c). The smoke test checks it |
| R15 | frontend/dialogs/OBSAbout.cpp | `QString ver = obs_get_version_string();` → `QString ver = CF_APP_VERSION;` | the About box shows the same full version |
| D01 | frontend/obs-main.cpp | after `CheckIfAlreadyRunning(already_running);` in `run_program`: when the single-instance mutex is held and this copy was started by a link (`cf_link_url`, set by D03), `cf_forward_link` hands the link to the running app and this copy exits 0 without the "already running" box. If it cannot (stock OBS holds the shared mutex, or the app does not answer within 5 s), startup goes on as before (the usual box) | a certifried-studio:// link opens the running app (Electron's second-instance) |
| D02 | frontend/obs-main.cpp | before `static const char *run_program_init`, Windows-only file-scope helpers (Task 2.8): `cf_link_ok` (a `certifried-studio://` link of at most 2048 characters, printable ASCII 0x21–0x7E only, no `"`, so the narrow best-fit ANSI argv can never read it differently from the wide command line); `cf_take_link_arguments` (see D03); `cf_link_pipe_name` = `\\.\pipe\certifried-studio-app-link-<user SID>-<session id>`, the name the bridge serves (`services/link-pipe.cpp`); `cf_forward_link`, which opens the pipe with `READ_CONTROL` and `SECURITY_IDENTIFICATION` and writes only when all three hold: the pipe's owner (`GetSecurityInfo`) is this user's SID (the bridge sets it explicitly), its server is in this logon session (`GetNamedPipeServerSessionId`), and the server is this same exe in long-path form (`GetNamedPipeServerProcessId`, `QueryFullProcessImageNameW`). A process of another account in this session (runas, secondary logon) cannot pass the owner check. It retries for 5 s while the app is still starting | the code D01 and D03 call |
| D03 | frontend/obs-main.cpp | in `main`, right before `obs_set_cmdline_args(argc, argv);`: `cf_take_link_arguments(argc, argv)`. A command line with `--cf-link` (in the wide command line or argv) must be exactly `<exe> --cf-link <url>` in both, saying the same, with a usable link: the link is kept in `cf_link_url` and `argc` becomes 1, so libobs' copy of the arguments, OBS's switch parser, Qt's `arguments()` and therefore OBS's restart list never hold it (a restart never carries `--cf-link`; the bridge reads the link from `GetCommandLineW()`). Any other command line with `--cf-link` (a crafted link that slipped in `--startstreaming` or other switches through a quote, a link that is not printable ASCII, another scheme, argv not saying the same) exits 0 and starts nothing | no pairing code in libobs, logs or restarts; a link can never add switches |
| M01 | frontend/utility/platform-windows.cpp | before `CheckIfAlreadyRunning`: `cf_claim_app_instance()` (Task 2.11), with the checks in `certifried/shared/app-exclusion.hpp` (header-only, included by a relative path; also run by the bridge test `app-exclusion`). Claim first: `CreateMutexExW(Local\CertiFriedStudio-App, SYNCHRONIZE)` with the security descriptor `O:<user SID>D:P(A;;0x00100000;;;<user SID>)` (owner this user; SYNCHRONIZE for this user only), held until the process ends. If it cannot be made, the app logs it and still starts (the bridge also logs when it cannot open it). Then Electron Studio counts as running when `OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\CertiFriedStudio-Electron")` succeeds or fails with ERROR_ACCESS_DENIED (an elevated Electron Studio's default DACL), or when a process whose image name is exactly `CertiFried Studio.exe` runs in this Windows session (`WTSEnumerateProcessesW`: no process handle needed, so an elevated one is seen; 0.2.31 and older create no mutex; our own `certifried-studio.exe` never matches). A quitting Electron Studio gets up to 2 s (10 x 200 ms). If it still runs, our mutex is released and `QMessageBox::warning("CertiFried Studio", "CertiFried Studio (the older app) is running. Quit it from its tray icon, then open this one.")` shows; it returns false | the app and Electron Studio never run at the same time (spec 3); Electron Studio 0.2.32 claims its mutex and then refuses while `OpenMutexW(SYNCHRONIZE)` on ours succeeds (`exclusive.js` `isHeld`, Task 2.1). The explicit DACL makes that open work for an unelevated Electron Studio while the app runs elevated (GPU priority): both tokens carry the same user SID, and SYNCHRONIZE is not a write right, so a High integrity label does not block it |
| M02 | frontend/obs-main.cpp | in `run_program`, right after `bool already_running = false;` (the QApplication and `AppInit` exist, nothing is loaded, no log is open): `if (!cf_claim_app_instance()) return 0;`, before the single-instance check and D01's link hand-off | a refused start returns from `run_program` like the "already running" Cancel: `~OBSApp` removes the crash sentinel, so the next start shows no "did not shut down properly" box (`exit()` would skip it) |
| G01 | frontend/widgets/OBSBasic.cpp | in `OBSBasic::OBSInit`, right before `InitPrimitives();` (after the first `ResetOutputs(); CreateHotkeys();`): a frontend event callback feeds a `static cf::OutputBusy` (certifried/shared/output-busy.hpp, via G02), and the frontend proc `void certifried_reset_outputs(out bool done)` is registered on `obs_get_proc_handler()`. Right before calling `ResetOutputs()` (what the Settings dialog does after OK) the proc itself checks, on the Qt UI thread and while the main window exists (`qApp ? OBSBasic::Get() : nullptr`), the shared rule: not `Active()`, no libobs output active or reconnecting (`obs_enum_outputs` + `obs_output_active`), and no output starting (STREAMING_STARTING / RECORDING_STARTING / REPLAY_BUFFER_STARTING until STARTED or STOPPED, at most 120 s). Otherwise done=false and nothing happens | the performance guard's not-live fixes (Task 3.3: switch_encoder, lower_output_res, lower_fps) change the profile's stream encoder or video settings; `ResetOutputs` is not a slot or a frontend API, and without it a new stream encoder type would only take effect at the next start. A stream that is still connecting is active nowhere yet, and rebuilding the outputs then would destroy it (fix round 1, I1). Tested by `certifried/build/rebrand-g01.test.mjs` |
| G02 | frontend/widgets/OBSBasic.cpp | after `#include <qt-wrappers.hpp>`: `#define CF_OUTPUT_BUSY_FRONTEND` and `#include "../../certifried/shared/output-busy.hpp"` (relative path, like M01's app-exclusion.hpp) | G01's proc applies the very same "outputs busy" rule as the performance guard (header-only, unit tested in the guard's `fixes-test.cpp`) |
| W01 | plugins/obs-websocket/src/websocketserver/WebSocketServer.cpp | in `WebSocketServer::Start`, before upstream's `if (conf->Ipv4Only) {`: reads its own `config.json` (`obs_module_config_path`) and, unless it has `"cf_allow_lan": true` (a JSON boolean), listens on `tcp::endpoint(address_v4::loopback(), port)` only. With `cf_allow_lan` true, upstream's listen calls (IPv4-only, dual-stack, IPv4 fallback) run unchanged. An unreadable file counts as not allowed | obs-websocket listens on 127.0.0.1 only (spec 10.5); obs-websocket 5.7.6 has no bind-address option. IPv6-only clients that connect to `::1` no longer can (Studio and the smoke test use 127.0.0.1). Tools > CertiFried Studio > "Allow other devices to control the app (websocket)" sets the switch; it takes effect at the next start |
| W02 | plugins/obs-websocket/src/obs-websocket.cpp | in `obs_module_post_load`, before the safe-mode check and `_webSocketServer->Start()`: `_config->Load();` | obs-websocket is a core module (`core/obs-websocket/`, loaded by `obs_load_core_modules`), so its `obs_module_load` reads `config.json` before certifried-bridge (a legacy-path plugin) loads; the bridge's `cf::ensureWebsocketConfig` writes the file in its `obs_module_load` and this makes the server use it. `Load()` also writes the file back (`Config::Save`), which reads the existing file and sets only obs-websocket's own keys, so `cf_allow_lan` and other keys stay. Seen in a cf.40 log: obs-websocket's `obs_module_load` lines come before `[certifried-bridge] loaded`. **Passwords:** on a real first run (no `config.json`) obs-websocket makes its own 16-character alphanumeric password at its `obs_module_load` and saves the file with the server off; the bridge keeps that password and turns the server and auth on (logged: "... back on"). The bridge makes its own 24-character password only when the file has none (empty, missing or not a string), e.g. a hand-edited file or the smoke fixture |
| C01 | frontend/OBSApp.cpp | 18× `"obs-studio/` → `"certifried-studio-app/` | own config folder: user dirs, global.ini, branches.json, profiles, scenes, plugin_manager, plugin_config, log upload subdir |
| C02 | frontend/OBSApp.cpp | 3× `"/obs-studio/` → `"/certifried-studio-app/` | own config folder: user.ini and the global.ini → user.ini migration |
| C03 | frontend/OBSApp_Themes.cpp | 2× `"obs-studio/` → `"certifried-studio-app/` | own config folder: user themes and debug QSS output |
| C04 | frontend/OBSApp_Themes.cpp | 1× `"/obs-studio/` → `"/certifried-studio-app/` | own config folder: user themes |
| C05 | frontend/dialogs/OBSLogViewer.cpp | 2× `"obs-studio/` → `"certifried-studio-app/` | own config folder: logs |
| C06 | frontend/obs-main.cpp | 6× `"obs-studio/` → `"certifried-studio-app/` | own config folder: logs, profiler data, crash reports |
| C07 | frontend/plugin-manager/PluginManager.cpp | 1× `"obs-studio/` → `"certifried-studio-app/` | own config folder: plugin manager settings |
| C08 | frontend/utility/CrashHandler.cpp | 1× `"obs-studio/` → `"certifried-studio-app/` | own config folder: crash sentinel |
| C09 | frontend/utility/CrashHandler_Windows.cpp | 1× `"obs-studio/` → `"certifried-studio-app/` | own config folder: crash logs |
| C10 | frontend/widgets/OBSBasic_MainControls.cpp | 1× `"obs-studio/` → `"certifried-studio-app/` | own config folder: Help > Show Log Files |
| C11 | frontend/widgets/OBSBasic_MainControls.cpp | `"/obs-studio"` → `"/certifried-studio-app"` | own config folder: File > Show Settings Folder |
| C12 | frontend/widgets/OBSBasic_Profiles.cpp | `"/obs-studio/` → `"/certifried-studio-app/` | own config folder: profiles |
| C13 | frontend/widgets/OBSBasic_SceneCollections.cpp | `"/obs-studio/` → `"/certifried-studio-app/` | own config folder: scene collections |
| C14 | frontend/utility/AutoUpdateThread.cpp | 4× `"obs-studio\\` → `"certifried-studio-app\\` | updater cache paths; unreachable with R08, renamed so nothing can write to obs-studio |
| C15 | frontend/utility/WhatsNewInfoThread.cpp | 1× `"obs-studio/` → `"certifried-studio-app/` | What's New cache; compiled on Windows but unreachable with ENABLE_WHATSNEW=OFF |
| C16 | frontend/importer/OBSImporter.cpp | `"obs-studio/basic/scenes/"` → `"certifried-studio-app/basic/scenes/"` | importer write destination; stock OBS collections remain importable via the importer's file picker |
| H01 | frontend/dialogs/OBSAbout.cpp | patron fetch condition gets `&& false` | no patron list fetch from obsproject.com/patreon/about-box.json. The else branch calls ShowAbout(), which returns at once on an empty patronJson |
| H02 | frontend/OBSApp.cpp | `handleUncleanShutdown(hasNewCrashLog)` → `(hasNewCrashLog && false)` | enableCrashUpload is false at its only call site, so the crash dialog has no "send report" checkbox and sendCrashReport stays false. The variable stays used, so there is no unused-variable warning |
| H03 | frontend/utility/CrashHandler.cpp | `crashUploadURL` → `""` | even the Help-menu path cannot upload. curl fails at once on an empty URL (no connection), and the existing failure path reports "upload failed" |
| H04 | frontend/utility/CrashHandler.cpp | `static_assert(!crashUploadURL.empty(), …)` → `static_assert(crashUploadURL.empty(), "CertiFried: crash log upload is disabled")` | H03 would otherwise fail to compile. It now asserts at compile time that the upload is off |
| H05 | frontend/widgets/OBSBasic_MainControls.cpp | log upload `RemoteTextThread("https://obsproject.com/logs/upload", …)` → `RemoteTextThread("", …)` | defence in depth for the hidden menu actions. curl fails at once and logUploadFailed is emitted |
| H06 | frontend/forms/OBSBasic.ui | `<addaction name="actionUploadCurrentLog"/>` → XML comment | hides Help > Log Files > Upload Current Log. The QAction and its slot still exist, so the build is unaffected |
| H07 | frontend/forms/OBSBasic.ui | `<addaction name="actionUploadLastLog"/>` → XML comment | hides Help > Log Files > Upload Previous Log |
| H08 | frontend/forms/OBSBasic.ui | `<addaction name="actionUploadLastCrashLog"/>` → XML comment | hides Help > Crash Reports > Upload Previous Crash Report |
| H09 | frontend/utility/AutoUpdateThread.cpp | `#define WIN_MANIFEST_URL "https://obsproject.com/update_studio/manifest.json"` → `""` | updater is already off (R08); the default URL string would otherwise stay in the exe and fail the URL scan |
| H10 | frontend/utility/AutoUpdateThread.cpp | `WIN_MANIFEST_BASE_URL` default → `""` | same as H09 |
| H11 | frontend/utility/AutoUpdateThread.cpp | `WIN_BRANCHES_URL` default → `""` | same as H09 |
| H12 | frontend/utility/AutoUpdateThread.cpp | `WIN_UPDATER_URL` default → `""` | same as H09 |
| H13 | frontend/dialogs/OBSAbout.cpp | `new RemoteTextThread("https://obsproject.com/patreon/about-box.json", …)` → `RemoteTextThread("", …)` | H01 already skips the fetch; this removes the literal even if the dead branch is not optimised away |
| H14 | frontend/oauth/AuthListener.cpp | `#define LOGO_URL "https://obsproject.com/assets/images/new_icon_small-r.png"` → `""` | the OAuth redirect page must not load an image from obsproject.com (unreachable without OAuth, but the string would ship) |
| H15 | frontend/utility/WhatsNewInfoThread.cpp | `#define WIN_WHATSNEW_URL "https://obsproject.com/update_studio/whatsnew.json"` → `""` | What's New is off (`ENABLE_WHATSNEW=OFF`), but the file is still compiled on Windows, so the default URL would stay in the exe and fail the URL scan (same as H09) |
| V01 | frontend/cmake/windows/obs.rc.in | CompanyName "OBS" → "CertiFried" | exe version info is hard-coded here, not taken from bootstrap.cmake |
| V02 | frontend/cmake/windows/obs.rc.in | FileDescription "OBS Studio" → "CertiFried Studio" | Task Manager shows FileDescription |
| V03 | frontend/cmake/windows/obs.rc.in | ProductName "OBS Studio" → "CertiFried Studio" | exe properties |
| V04 | frontend/cmake/windows/obs.rc.in | InternalName "obs" → "certifried-studio" | exe properties |
| V05 | frontend/cmake/windows/obs.rc.in | OriginalFilename "obs" → "certifried-studio" | exe properties |
| V06 | frontend/cmake/windows/obs.rc.in | Comments → "Free streaming and recording app" | exe properties |
| V07 | frontend/cmake/windows/obs.manifest | `<description>` → "CertiFried Studio" | exe manifest |
| A01 | frontend/forms/OBSAbout.ui | name label "OBS Studio" → "CertiFried Studio" | About box |
| L01 | frontend/data/locale/en-US.ini | AlreadyRunning.Title → "Already running" | the single-instance mutex `OBSStudioCore` is kept (shared with stock OBS on purpose, see below), so the title must not claim which app is running |
| L02 | frontend/data/locale/en-US.ini | AlreadyRunning.Text → "CertiFried Studio or OBS Studio is already running. Running both at once can break game capture and the virtual camera. …" | factual message for the shared mutex |
| L03 | frontend/data/locale/en-US.ini | About.Info → "CertiFried Studio is a free streaming and recording app. Built on open-source software. See the licence link below." | About box; trademark fallback wording (BRANDING.md) |
| L04 | frontend/data/locale/en-US.ini | About.Contribute "Support the OBS Project" → "Support open-source software" | About box heading; the upstream Donate and Get Involved links stay (they only open a browser) |
| I01 | frontend/cmake/windows/obs-studio.ico | replaced by certifried/branding/app.ico | exe icon |
| I02 | frontend/forms/images/obs.png | replaced by certifried/branding/app-256.png (256x256 PNG) | main window, About box, idle tray icon, stats and projector windows |
| I03 | frontend/forms/images/tray_active.png | replaced by certifried/branding/tray-active-256.png (256x256 PNG) | tray icon while live or recording |
| I04 | frontend/forms/images/obs_paused.png | replaced by certifried/branding/tray-paused-256.png (256x256 PNG) | tray icon while recording is paused |

### "obs-studio" literals deliberately left unchanged

| file | literal | why |
|------|---------|-----|
| frontend/plugin-manager/PluginModuleLoader_Windows.cpp | `"obs-studio/plugins/%module%"` | shared third-party plugin folder `C:\ProgramData\obs-studio\plugins` (spec 10.4) |
| frontend/utility/GoLiveAPI_PostData.cpp | `client.name = "obs-studio"` | client identifier sent to the streaming service, not a path |
| frontend/utility/models/multitrack-video.hpp | `string name = "obs-studio"` | client identifier, not a path |
| frontend/updater/updater.cpp, frontend/updater/init-hook-files.c | `L"\\obs-studio"`, `L"obs-studio"`, `L"obs-studio-hook\\"` | unused: OBS's updater.exe is only started by the frontend's update check, which R08 disables. The hook path is the shared ProgramData game-capture hook folder that win-capture also uses |
| frontend/utility/platform-windows.cpp | `"data/obs-studio/"`, `OBS_DATA_PATH "/obs-studio/"` | the frontend's install data folder (`data/obs-studio`), not a config path. Task 5 packaging keeps it |
| frontend/utility/MacUpdateThread.cpp, frontend/plugin-manager/PluginModuleLoader_MacOS.mm, _Linux.cpp, _BSD.cpp, _Flatpak.cpp, platform-x11.cpp | various | not compiled on Windows |
| libobs-d3d11/* | `"obs-studio/shader-cache"` | ProgramData shader cache inside the official, unmodified libobs-d3d11.dll |
| plugins/obs-ffmpeg/* | `"service_provider", "obs-studio"` | stream metadata from the official plugin, not a path |

Because W01 and W02 change obs-websocket, `ours.json` ships our built `core/obs-websocket/obs-websocket.dll` (and .pdb) instead of the official one; its `data/` (locales) stays official.

Also unchanged on purpose: the Windows single-instance mutex name `OBSStudioCore` in frontend/utility/platform-windows.cpp. With a shared name, running stock OBS and CertiFried Studio together still gives the "already running" warning. Two copies at once can fight over game-capture hooks and the one virtual camera.

## CMake overrides (no file edits)

Passed on the configure command line in CI:

| option | value | why |
|--------|-------|-----|
| `ENABLE_WHATSNEW` | `OFF` | no What's New fetch from obsproject.com |
| `ENABLE_SERVICE_UPDATES` | `OFF` | rtmp-services uses the bundled services.json and never downloads it |
| `OBS_VERSION_OVERRIDE` | `<upstream>-cf.<n>` from `certifried/build/version.mjs` (Task 5) | our version format |
| `CF_UPDATE_REPO` | `xXDeath420Xx/certifried-studio-app` | our updater reads GitHub Releases (Task 7) |
| `TWITCH_CLIENTID`, `TWITCH_HASH`, `RESTREAM_CLIENTID`, `RESTREAM_HASH`, `YOUTUBE_CLIENTID`, `YOUTUBE_CLIENTID_HASH`, `YOUTUBE_SECRET`, `YOUTUBE_SECRET_HASH` | left unset | no OAuth integrations, and nothing leaves the PC. Without them the OAuth features are not compiled in |
| `OAUTH_BASE_URL` | `http://127.0.0.1/oauth-disabled/` | OAuth integrations are not compiled (no client IDs); removes the last obsproject.com string from the exe |
| `COMPAT_URL` | empty | win-capture downloads game-capture compatibility data from obsproject.com/obs2_update/win-capture at every start; 33.0.3's `ENABLE_COMPAT_UPDATES` option is not checked in the code, so only the URL can turn it off. With an empty URL the request fails at once with no connection (found by the CI smoke test's no-network check). Because the official `win-capture.dll` has the URL compiled in, `ours.json` ships our built `core/win-capture/win-capture.dll` (and .pdb); the game-capture hooks, inject helpers and offsets tools in `core/win-capture/data/` stay official (`official-required.json`) |
| `GPU_PRIORITY_VAL` | left unset | it only affects libobs-d3d11. We ship the official, unmodified `libobs-d3d11.dll`, which already has OBS's GPU priority compiled in (spec 10.1) |

## Local builds and our release tags

Our releases are tagged `v<version>` (e.g. `v33.0.3-cf.27`). OBS's 32-bit sub-configure (`cmake/windows/architecture.cmake`) does not receive `OBS_VERSION_OVERRIDE`, so it runs `git describe --tags` (`cmake/common/versionconfig.cmake:11`). Once a `v*` tag is fetched, describe returns it and configure fails with `VERSION "v33.0.3" format invalid`. CI deletes these tags after checkout. Locally, delete them before configuring: `git tag -d $(git tag -l "v*")` (version.mjs only uses the upstream `<major>.<minor>.<patch>` tags).

## CI smoke test (plan Task 9 step 3)

Decided from the first CI runs on `windows-2025-vs2026` (2026-12-10). The hosted runner has no GPU, but libobs-d3d11 creates a D3D11 device on the Microsoft Basic Render Driver (log: `Loading up D3D11 on adapter Microsoft Basic Render Driver (0)`, `D3D11 loaded successfully, feature level used: b000`). Recording, stats and every other check work there, so the smoke test is a **required** step in `certifried-build.yaml` (no `continue-on-error`), and `certifried-promote.yaml` does not ask for a `smoke-<version>.txt` (`REQUIRE_SMOKE_FILE: 'false'`).

The first runs found two real problems, both fixed before the smoke test was made required:

| check | cause | fix |
|-------|-------|-----|
| no-network | the official `win-capture.dll` downloads compatibility data from obsproject.com at every start | `COMPAT_URL` override and our own `win-capture.dll` (CMake overrides above) |
| clean-exit | `StopRecord` can answer before the recording output has stopped; closing then shows the "Active Outputs" prompt and the app never exits | `smoke.mjs` waits for `GetRecordStatus.outputActive` to be false before closing |

The smoke step uploads its output, the app logs and (if the app does not exit) a desktop screenshot as the `smoke-<version>` artifact.

If a future runner image cannot create a D3D11 device, put `continue-on-error: true` back on the step with the reason here, and set `REQUIRE_SMOKE_FILE: 'true'` in `certifried-promote.yaml` so promotion needs a passing smoke file from a real PC.

## Engine dependencies (rulings R17, R18)

`certifried/build/engine.mjs` builds `studio-engine` from pinned inputs only (`certifried/engine/*.json`).

- **whisper.cpp** (`whisper-pin.json`): Studio keeps whisper-server and its DLLs in its private repository, so the engine takes them from a `.tar.gz` asset on this repo's release `engine-deps-whisper-<first 12 hex of the asset's sha256>`, checked against the pin's sha256. The build does not use the Studio download site or any Electron Studio build. `certifried/build/whisper-mirror.mjs` made the asset from the published Electron Studio build named in the pin's `origin`: exactly the files that build ships under `resources/app.asar.unpacked/src/voice/whisper`. **Reproducibility:** the uncompressed tar is the same bytes for the same files on any platform: name order, mode 0644, owner 0 and time 0 (`flatTarGz`). The gzip layer depends on the zlib that compresses it. The published asset was made with Node v22.21.0 on win32/x64 (zlib 1.3.1-470d3a2, level 9), and two runs there gave the same bytes. To check it elsewhere, compare the gunzipped tar, or the files, not the `.tar.gz` digest. The pin is the digest of the uploaded file, so the build never depends on re-compressing. The files' licence must equal the one in the pinned public tree (checked at every build).
  - The release is a prerelease and never "latest". The updater skips it (its tag is not a version), and `certifried-promote.yaml` refuses it (not `v<version>`).
  - Its tag is on an **orphan commit** (one `ENGINE-DEPS.md`, no parent). `git describe --tags` (OBS's `versionconfig.cmake`, see above) only sees tags reachable from HEAD, so it never sees this one. Never put an `engine-deps-*` tag on a branch commit.
  - Never delete the release while a pin names it.
  - To bump: run `node certifried/build/whisper-mirror.mjs --electron <CertiFried-Studio-Portable-<v>.exe> --sha256 <its sha256> --studio-version <v> --out <dir>`, make an orphan commit (`git hash-object -w`, `git mktree`, `git commit-tree`), push it as the tag it prints (`git push origin <commit>:refs/tags/engine-deps-whisper-<sha12>`), then `gh release create <tag> <archive> --verify-tag --prerelease --latest=false`, and commit the pin it prints (with this repo's owner/name in the URL).
- **Settings backups share one keep-5 set (ruling R13).** Studio's one-time Electron import backs up the config root to `backups\<yyyy-mm-dd_hhnnss>-before-studio-import`, with the installer's stamp and name form. The installer's `PruneBackups` (keep the newest 5) and the import's own pruning therefore count both kinds together: a `*-before-studio-import` backup is pruned once five newer backups of either kind exist. This is intended.
- **Stream Deck and Loupedeck plugins**: Studio ships `com.certifried.studio.streamDeckPlugin` and `CertiFried.lplug4` as extraResources, and main.js looks for them under `process.resourcesPath`, which is `<app>\studio-engine` in the app. `engine.mjs` builds both from `desktop/streamdeck-plugin` and `desktop/loupedeck-plugin` of the same pinned commit as Studio, the way their own `pack` scripts do (rollup + `streamdeck pack`; esbuild `build.mjs` + `logitoolkit pack`). The lockfile is checked first (every entry has an integrity and a registry.npmjs.org source), then `npm ci --ignore-scripts`. Each file must be a zip with the entries its app needs, and goes to `studio-engine\streamdeck\` and `studio-engine\loupedeck\` (`ours.json`). The published Electron Studio 0.2.32 build does not contain either file.

## Release log

- 2026-12-11: a beta built from a documentation-only commit, used by plan Task 11 step 5 to test the update path (download, install on quit, roll back). It has no code change from 33.0.3-cf.30.
- 2026-12-11: a beta with the ruling R29 fixes from the owner-PC acceptance run: the app restarts after an update or rollback installs on quit (`/RELAUNCH=1`), the settings backup skips browser caches, copies long paths with robocopy and stops the update if it still fails, the title shows the full version (R13–R15), and "Copy my OBS Studio settings" also copies `scripts\`.
- 2026-12-11: R29 fix round 1. Rollback is never offered below 33.0.3-cf.37, the first installer that backs up safely and restarts the app; older kept installers show "Can't roll back below 33.0.3-cf.37". The "did not install" notice now needs a fresh record (under a day old) and an ended Setup log, and it no longer blocks the main window. The script-path rewrite only touches the collections copied from OBS Studio in that run. Script paths left pointing elsewhere are reported in a message and in the Setup log.
- 2026-12-11: a beta built from a documentation-only commit for the owner-PC re-test of ruling R29 (plan Task 11 step 5): update 33.0.3-cf.40 to this build with the app open, then roll back to 33.0.3-cf.40, to check the automatic restart, the settings backup and that the restarted app is not elevated. It has no code change from 33.0.3-cf.40.
- 2026-12-12: stage 2 beta (plan Task 2.12). Studio runs inside the app: studio-engine on its own Node 22 in a job object, the Studio dock and server docks, native dialogs, shortcuts, links, sounds and the mic tap, and obs-websocket on 127.0.0.1 with a password. The app will not run alongside Electron Studio. Its first start imports Electron Studio's settings, after a `*-before-studio-import` backup. The settings backup skips Studio's voice models, CUDA runtime and logs (R12). whisper.cpp comes from this repo's engine-deps release (R17). The Stream Deck and Loupedeck plugin files ship in `studio-engine` (R18). The smoke test also checks that no listener of the app or its engine is off the loopback, and that no engine process is left after a graceful exit.
- 2026-12-13: stage 2 fixes beta (Task 2.14, ruling R32), 33.0.3-cf.86. Studio 0.2.33 inside (LiveBot 06210c6): a Voicemeeter "mic up" then "mic down" goes back to where it was (reads wait until Voicemeeter's values are current, one bounded deadline per read), closing a protected program by voice is refused before "confirm", and the Electron import backup leaves out `studio\logs`. The built-in CertiFried chat, activity and controls docks take the places of the custom docks they replaced (same dock area, tab group or floating spot, shown or hidden as before); the place counts as settled only at a clean exit, so a crash lets the next start try again, and a custom dock the person made with the same title is left alone.
