# CertiFried Studio (all-in-one), stages 2–5: Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Finish the one-app CertiFried Studio. Studio runs inside the app with no Electron (stage 2). The app gets a performance guard (stage 3), a first-run experience other streamers can use (stage 4), and Veyra running headless inside it (stage 5).

**Architecture:**
- **Studio's code is reused unchanged.** Studio's `src/main` runs on a bundled Node as `studio-engine`, a child of `certifried-studio.exe`. A drop-in `electron` module routes every Electron call either to the bridge plugin or to a local WebSocket that the Studio dock talks to.
- **The bridge plugin owns the native side.** It supervises the children in a job object and owns the mic tap, sound output, dialogs, hotkeys, tray items and docks.
- **The performance guard** is a second plugin that reads libobs stats.
- **Veyra runs as a separate GPL program in headless mode.** It writes every finished frame into named shared D3D12 textures, and a `veyra-source` plugin reads them in D3D11.

**Tech Stack:**
- The app: C++17, Qt 6 and libobs 33.0.3, built with CMake and MSVC 2026. The installer is Inno Setup. CI runs on GitHub Actions on `windows-2025-vs2026`.
- Studio and the engine: Node 22 LTS (portable `node.exe`) and `node:test`. The engine uses `ws`, which is already a Studio dependency, and `koffi`.
- Veyra: C++20, D3D12 and Qt 6.8.3, built with CMake presets and vcpkg.

**Spec:** `certifried/docs/specs/2026-12-08-certifried-studio-app-design.md` (owner-approved). Stage 1 plan: `certifried/docs/plans/2026-12-10-certifried-studio-app-stage1.md`. Research notes: section "Facts this plan relies on" below.

## Global Constraints

- The upstream base is OBS release tag `33.0.3`. Follow release tags only. libobs and the plugin ABI are unchanged, and libobs keeps the file name `obs.dll`.
- The product name is `CertiFried Studio`. No OBS name or logo appears in the product name, icon, window title or installer branding. The exe is `certifried-studio.exe`.
- The config root is `%APPDATA%\certifried-studio-app`. It is never `%APPDATA%\CertiFried Studio`, which belongs to Electron Studio, and the app never writes there.
- Never write to `%APPDATA%\obs-studio`. Imports copy, never move.
- The install folder is `%LOCALAPPDATA%\Programs\CertiFried Studio App`. The install is per-user with no admin prompt, and a portable build ships alongside it.
- Version format is `<upstream>-cf.<n>`. A beta is a GitHub prerelease. Only the owner promotes a release to stable.
- No cost: free GitHub-hosted runners on public repos, GitHub Releases, and unsigned installers.
- The app and Electron Studio never run at the same time. Each refuses to start while the other runs and says why. The app takes over the same pairing (spec 3).
- **Nothing leaves the PC by default.** No telemetry, no install id, and no obsproject.com calls (spec 8).
- **Local security (spec 10.5):**
  - Every local server binds 127.0.0.1 only.
  - studio-engine requires the per-launch token on every request and WebSocket.
  - Host and Origin must be the engine's own `127.0.0.1:<port>`.
  - The token never appears in any log.
  - obs-websocket listens on 127.0.0.1 only, with a password.
- The stream and recording never depend on a child process being alive. A crashed child is restarted with backoff and produces a non-blocking notice only (spec 5).
- Licences: the combined app is AGPL-3.0. Veyra stays a separate GPL-3.0 program. NVIDIA runtimes are never shipped inside the app (owner decision Q5).
- Studio's renderer files (`index.html`, `app.js`, `extras.js`, `tools.js`, `games.js`, `mcp.js`) run unchanged inside the dock.
- **Stage gate (spec 10.8).** A stage is done only when all of these hold:
  - no new missed or skipped frames versus the baseline;
  - RAM below the baseline from stage 2 on (baseline total 5734.8 MB: `certifried/measurements/2026-12-10-baseline-stock-obs.json`);
  - the Studio checklist passes;
  - the CI smoke test passes.
- Owner-PC rules for every test task:
  - Never stream, record, or start the replay buffer or virtual camera.
  - Never test while the owner is live.
  - Never force-kill the owner's apps. Quit Electron Studio only through its tray **Quit**.
  - Start GUI apps through WMI `Win32_Process.Create`.
  - Never touch Notepad windows.
  - Use 127.0.0.1, never localhost.
  - Leave the PC as found unless the owner said otherwise.

## Review Focus

1. **The owner goes live while studio-engine crashes or restarts.** The stream and recording continue. The dock shows "Studio is restarting…", the engine is back within backoff, and pairing reconnects. *(Task 2.6 test `engine-crash-while-output-active`.)*
2. **The mic source chosen for voice is renamed, removed, or muted in OBS.** Voice reports mic "off" with the reason `source_missing`, matching today's `voice:mic` reasons. It recovers when a source with that name returns, and never crashes OBS. *(Task 2.9 tests.)*
3. **The sound output device is unplugged or changed mid-sound.** Playback falls back to the Windows default device and reports `playback_error` as today. The next sound plays. *(Task 2.10 tests.)*
4. **Electron Studio is started while the app runs, the app is started while Electron Studio runs, or the app is started twice.** Each case is refused with a clear message, with no pairing tug-of-war and no orphan engine. *(Tasks 2.1, 2.11 tests.)*
5. **The Veyra producer dies, the capture card is held elsewhere, or the GPU adapter differs from OBS's.** The Veyra source shows a status frame with plain text, all handles are released, and nothing crashes. *(Tasks 5.1, 5.4 tests.)*

---

## Facts this plan relies on (verified 2026-12-11 by reading the code)

**Studio** (`desktop/studio` in CertiFriedUtility, 0.2.31)
- Only `src/main/main.js:35` and the three preloads `require('electron')`. Every other module receives what it needs by injection.
- Electron APIs used:
  - `app`: getPath for userData, appData, documents and pictures; getVersion; isPackaged; single-instance lock and second-instance; setLoginItemSettings; setAsDefaultProtocolClient; quit and exit.
  - Windows and IPC: `BrowserWindow` (main, hidden audio and prompt windows), `Tray`, `Menu`, `nativeImage`, `ipcMain`.
  - Services: `safeStorage`, `globalShortcut`, `session` permission handlers, `clipboard.writeText`.
  - `shell`: openExternal, openPath, showItemInFolder, readShortcutLink.
  - `dialog`: showOpenDialog and showErrorBox.
- IPC:
  - The renderer allowlists live in `src/preload/preload.js:6-23`: 110 `CALLS` and the `PUSHES` list (state, activity, pair-code, voice-level, voice-log, voice-pc-help, voice-pc-apps, heart, input-seen).
  - `handle()` at main.js:1515 wraps results as `{ok:true,...}` or `{ok:false,error,code}` and rejects senders other than `mainWindow.webContents`.
- Audio window (`audio.html`/`audio.js`, preload `window.audioBridge`):
  - **Mic:** 512-sample Int16 frames at 16 kHz mono, plus an RMS level, go out as `voice:pcm`/`voice:level`, and mic state as `voice:mic` on/error/off.
  - **Sounds:** `audio:play {id,src,volume,sinkId}`, `audio:stop`, `audio:devices` and `audio:pc-feedback` tones; replies are `audio:started/ended/error/reply`.
  - Sound sources are `https://` or `file://` URLs.
- Secrets: `config.js` takes an injected `safeStorage` object with `isEncryptionAvailable`, `encryptString` and `decryptString`. The file is `<userData>/secrets.json`.
- `index.html` CSP is `default-src 'none'` with no `connect-src`, so a WebSocket is blocked unless the CSP is changed.
- OBS connection: `obs.js` defaults to 127.0.0.1:4455 with the password secret `obsPassword`. `obs-docks.js` and `obs-config.js` honour `CF_STUDIO_OBS_DIR` and `CF_STUDIO_OBS_CONFIG`.
- `pc-run.js` protects `path.basename(process.execPath)`.
- `updater.js` uses `electron-updater`.
- Tests run with `node --test --test-force-exit --test-concurrency=1 "test/*.test.js"`.
- The public mirror is `github.com/xXDeath420Xx/LiveBot` (path `desktop/studio`), published by `scripts/publish-github.sh` on the server.

**App** (certifried-studio-app, branch `stage1`, HEAD `bb6731df2`)
- The bridge (`certifried/plugins/certifried-bridge`) holds only the updater today. It has a `certifried-bridge-core` static library (no libobs) with ctest unit tests.
- obs-browser exposes `obs_browser_init_panel()` and `QCef::create_widget` (`plugins/obs-browser/panel/browser-panel.hpp:62,94`).
- The frontend API has `obs_frontend_add_dock_by_id`.
- obs-websocket 5.7.6 has **no bind-address option**. `WebSocketServer.cpp:104-111` listens on all interfaces. Config is in `plugin_config/obs-websocket/config.json`.
- `frontend/plugin-manager` with `obs_add_disabled_module` exists in 33.0.3.
- Stats come from `obs_get_lagged_frames`, `obs_get_total_frames`, `obs_get_average_frame_time_ns`, `video_output_get_skipped_frames`, `obs_output_get_frames_dropped` and `obs_output_get_congestion`. Audio buffering is only in the log.
- libobs D3D11 has `gs_texture_open_nt_shared` (uint32 handle) and `gs_get_device_obj`.
- Upstream edits are build-time rebrand rules (`certifried/build/rebrand-rules.json`) listed in `PATCHES.md`. Never commit edits to upstream files.

**Veyra fork** (`C:\Users\crawf\Documents\CertiFried\veyra-fork`, `xXDeath420Xx/Veyra-NRVideo`, branch `certifried`)
- `veyra_engine` links no Qt. Engine-only harnesses drive `engine::EngineController` with a plain HWND (`tests/integration/LivePresentationTests.cpp`).
- `PresentCapture` (`include/veyra/engine/PresentCapture.h`) receives every final frame, including generated ones, inside the present command list. It provides `submitted(fence,value)`. Sinks are chained through `PresentCaptureFanout` (`EngineController.h:398-406`).
- Output formats: SDR `R8G8B8A8_UNORM`; HDR `R16G16B16A16_FLOAT` or `R10G10B10A2_UNORM`. `forceSdrPreview` forces SDR.
- Shared-handle code to copy from: `Rdna3NrBackend.cpp:126-170` (D3D12 shared heap and fence) and `ScreenCaptureSource.cpp:348-400`.
- `PlaybackServer` (127.0.0.1:18765, bearer-token `/control/*` routes) is the existing control surface.
- Settings live in `<dataDir>/qml-preferences.v1.json`, `capture-preferences.v1` and `presets.v1`. `PlayerUiFacade` and `CapturePreferenceStore` are Qt-free.

## Owner decisions this plan assumes (asked 2026-12-11; answers recorded in the ledger)

The plan is written for the recommended answers below. Any different answer is applied as a ruling before the affected task starts.

- **Q1.** Standing approval to:
  - publish app betas;
  - land Studio changes on CertiFriedUtility `main` through `deploy.sh land` and the public GitHub publish;
  - publish Electron Studio updates to the Studio feed;
  - quit and restart the owner's Electron Studio for tests while the owner is not live.
- **Q2.** Stage measurements run unattended on the owner's PC (no game) at each stage. The owner does one real-game measurement plus the checklist at the end.
- **Q3.** Nothing on another device uses OBS's websocket, so it binds to 127.0.0.1 only, with an "Allow other devices on my network" setting that defaults to off.
- **Q4.** Electron Studio stays installed as a fallback until stage 5 passes. Then the app offers to uninstall it.
- **Q5.** No NVIDIA runtimes ship in the app. The Veyra integration runs from the user's own Veyra install, which already carries the runtimes, so no NVIDIA contact is needed.
- **Q6.** On the owner's PC, the IN-GAME scene gets the new Veyra source. The old virtual-camera item is kept hidden as a fallback, and Veyra starts with the app.
- **Q7.** At the end, stop at "ready to promote". The owner promotes and decides on the public release.

## Repositories, branches, landing

- **App:** `C:\Users\crawf\Documents\CertiFried\certifried-studio-app`, a new branch `stages2-5` from `stage1`. Each stage's last task publishes a beta from this branch. The default-branch handling follows ruling R27 of stage 1.
- **Studio:**
  - Work in a new PC worktree `C:\Users\crawf\Documents\CertiFried\studio-engine` (branch `studio-engine` from CertiFriedUtility `origin/main`).
  - Land it in Task 2.4: rebase, `scripts/internal-git/scan-check.sh`, push main, `deploy.sh land`, `scripts/publish-github.sh --push`.
  - The engine is pinned to the resulting public commit.
- **Veyra:** in `C:\Users\crawf\Documents\CertiFried\veyra-fork`, a new branch `certifried-headless` from `certifried`. It is merged into `certifried` after Task 5.3.

---

## STAGE 2: Studio inside the app

### Task 2.1: Studio host flags, mutual exclusion, and app-host guards (Studio repo)

**Files:**
- Create: `desktop/studio/src/main/exclusive.js`, `desktop/studio/test/exclusive.test.js`, `desktop/studio/test/host-app.test.js`
- Modify: `desktop/studio/src/main/main.js` (startup only), `desktop/studio/src/main/updater.js`, `desktop/studio/src/main/obs-docks.js`, `desktop/studio/src/main/pc-run.js`, `desktop/studio/src/renderer/app.js`

**Interfaces:**
- Produces: `exclusive.js` exports `claim(name: string) → {ok: boolean, release(): void}` (koffi `CreateMutexW`; `ok:false` when `GetLastError()==ERROR_ALREADY_EXISTS`) and `isHeld(name: string) → boolean` (`OpenMutexW(SYNCHRONIZE)`).
  - Mutex names: `Local\CertiFriedStudio-Electron` and `Local\CertiFriedStudio-App`.
- Produces: `const HOST = process.env.CF_STUDIO_HOST === 'app' ? 'app' : 'electron'`, exported from a new `src/main/host.js`, and `state.host` in the pushed state.

- [ ] **Step 1: Write the failing tests.**
  - `exclusive.test.js`: `claim('Local\\CF-test-<pid>')` → `ok:true`. A second `claim` in a child process → `ok:false`. After `release()`, `isHeld` → false.
  - `host-app.test.js`, with `CF_STUDIO_HOST=app`:
    - (a) `updater.createUpdater(...).state()` returns `{status:'app', text:'Updates come with CertiFried Studio'}` and never requires `electron-updater`.
    - (b) `obs-docks` `isObsRunning()` resolves `true` without running tasklist.
    - (c) `pc-run`'s protected names include `basename(process.env.CF_STUDIO_HOST_EXE)` (e.g. `certifried-studio.exe`), so "close CertiFried Studio" is refused with the existing protected-process refusal.
    - (d) The state pushed to the renderer contains `host:'app'`.
- [ ] **Step 2:** Run `node --test --test-force-exit --test-concurrency=1 test/exclusive.test.js test/host-app.test.js`. Expected: FAIL.
- [ ] **Step 3: Implement.** In main.js, before `requestSingleInstanceLock`, when HOST is `'electron'`:
  - If `isHeld('Local\\CertiFriedStudio-App')`, call `dialog.showErrorBox('CertiFried Studio', 'The new CertiFried Studio app is running. Close it first, then open this one.')` and `app.exit(0)`.
  - Otherwise `claim('Local\\CertiFriedStudio-Electron')`.
  - Renderer (`app.js`): when `state.host === 'app'`, hide the "Install docks into OBS", "Install theme" and "Set up OBS" controls. Selectors are whatever `app.js` uses for those buttons; the implementer finds them.
- [ ] **Step 4:** Run the full Studio suite (`npm test` in `desktop/studio`). Expected: all pass, with the previous skip count unchanged (4 skipped).
- [ ] **Step 5:** Commit: `feat(studio): app-host flags and mutual exclusion with the all-in-one app`.

### Task 2.2: studio-engine core: electron shim, stdio host link, boot (Studio repo)

**Files:**
- Create: `desktop/studio/src/engine/engine-main.js`, `src/engine/electron-shim.js`, `src/engine/host-link.js`, `src/engine/dpapi.js`
- Create tests: `test/engine-shim.test.js`, `test/engine-hostlink.test.js`, `test/engine-boot.test.js`, `test/dpapi.test.js`

**Interfaces:**
- **Entry point:** `node engine-main.js`. The bridge writes one JSON handshake line on stdin:
  - `{v:1, userData, resourcesPath, appVersion, hostExe, obs:{port, password}, token, httpPort:0}`
  - `httpPort:0` means "pick a free port".
  - After the handshake, stdin and stdout carry **frames**: 4-byte little-endian length N, then a 1-byte type, then N−1 bytes.
  - Type `0x01` is UTF-8 JSON. Type `0x02` is a mic PCM frame: a float32 LE `level`, then 512 Int16 LE samples. Total N = 1+4+1024.
  - `console.*` is redirected to stderr. stdout carries only frames.
- **JSON messages:**
  - Requests: `{id, method, params}`. Replies: `{id, result}` or `{id, error:{message, code}}`. Events: `{event, data}`.
  - Engine to bridge methods: `dialog.open`, `dialog.error`, `prompt.show`, `shell.readShortcut`, `clipboard.write`, `app.setLoginItem`, `hotkey.register`, `hotkey.unregister`, `tray.set`, `window.show`, `docks.set`, `sound.play`, `sound.stop`, `sound.devices`, `sound.tone`, `mic.sources`, `mic.start`, `mic.stop`.
  - Bridge to engine events: `mic.state`, `sound.started`, `sound.ended`, `sound.error`, `hotkey.pressed`, `tray.click`, `link`, `host.quit`. Mic PCM arrives as type `0x02` frames.
  - Engine to bridge events: `engine.ready {httpPort}` and `engine.log` (level, message; never secrets).
- **`electron-shim.js`** exports the subset of Electron that main.js uses, with these semantics:
  - `app.getPath('userData')` returns the handshake `userData`. `appData`, `documents` and `pictures` return the Windows known folders (koffi `SHGetKnownFolderPath`).
  - `app.getVersion()` returns Studio's `package.json` version.
  - `app.isPackaged` is true.
  - `requestSingleInstanceLock()` returns true. `setLoginItemSettings` sends `app.setLoginItem`. `setAsDefaultProtocolClient` returns true and does nothing.
  - `app.whenReady()` resolves after the handshake.
  - `app.quit` and `app.exit` flush and exit the process.
  - `BrowserWindow` is a fake. A window loading `index.html` is the **dock window**:
    - `webContents.send(ch, data)` broadcasts a push to authenticated renderer sockets (Task 2.3).
    - `show()` and `focus()` send `window.show`.
  - A window loading `audio.html` is the **audio window**. Its `webContents.send('audio:play'|'audio:stop'|'voice:start'|'voice:stop'|'audio:pc-feedback', d)` maps to `sound.play`, `sound.stop`, `mic.start`, `mic.stop` and `sound.tone`. Bridge events come back as the `ipcMain` events main.js expects (`audio:started`/`ended`/`error`, `voice:pcm` with an ArrayBuffer, `voice:level`, `voice:mic`). `audio:devices` requests map to `sound.devices` (kind `audiooutput`) or `mic.sources` (kind `audioinput`), and the reply shape is `{id, groupId:'', label}`.
  - A window loading `prompt.html` sends `prompt.show`, and the answer is delivered as the `prompt:answer` event.
  - `ipcMain.handle` and `ipcMain.on` keep a registry. Task 2.3's socket layer calls registered handlers with a fake `event` whose `sender` is the dock window's `webContents`, so `handle()`'s sender check passes.
  - `Tray` and `Menu` are fakes. `setContextMenu(Menu.buildFromTemplate(t))` sends `tray.set {items:[{id,label,enabled}]}`. `tray.click` invokes that item's `click`.
  - `globalShortcut.register(acc, cb)` sends `hotkey.register {id, accelerator}` and returns true. `hotkey.pressed {id}` calls `cb`.
  - `safeStorage` comes from `dpapi.js`: `encryptString` = `CryptProtectData`, `decryptString` = `CryptUnprotectData`, `isEncryptionAvailable` = true.
  - `shell.openExternal` and `shell.openPath` use koffi `ShellExecuteW` with `"open"`. `showItemInFolder` runs `explorer.exe /select,"<path>"` via `win-paths`. `readShortcutLink` is **synchronous** in Electron, so the shim returns details from a cache that `engine-main` pre-fills via `shell.readShortcut` for the paths `pc-lists` scans. If a path is not cached, it does a synchronous bridge round trip. The implementer reads `pc-lists.js` to pick the cleaner option, records it in the report, and keeps the return shape `{target, args, cwd, description, icon, iconIndex}`.
  - `dialog.showOpenDialog` sends `dialog.open` and returns `{canceled, filePaths}`. `showErrorBox` sends `dialog.error`.
  - `clipboard.writeText` sends `clipboard.write`.
  - `session.defaultSession.setPermission*Handler` and `app.commandLine.appendSwitch` do nothing.
  - `nativeImage.createFromPath` returns `{path}`.
- **`engine-main.js` boot sequence:**
  1. Read the handshake.
  2. Set `process.env.CF_STUDIO_HOST='app'`, `CF_STUDIO_HOST_EXE=hostExe`, `CF_STUDIO_USER_DATA=userData`, `CF_STUDIO_OBS_DIR=<config root>` and `CF_STUDIO_OBS_CONFIG=<config root>\plugin_config\obs-websocket\config.json`.
  3. Install a resolver hook so `require('electron')` returns the shim (`Module._resolveFilename` override for exactly the id `'electron'`).
  4. Write the handshake obs port into `settings.json` `obs.port` and `obs.host='127.0.0.1'`, and the password into secret `obsPassword`, using `config.js` with the DPAPI safeStorage, before requiring main.js.
  5. Require `../main/main.js`.
  6. Emit `engine.ready` once Task 2.3's server is listening.

- [ ] **Step 1: Write the failing tests.**
  - **`engine-hostlink`:** frame encode/decode round trip for types 1 and 2. A partial frame is buffered until complete. A length over 1 MiB is rejected and closes the link.
  - **`engine-shim`:** the shim object exposes every Electron member main.js uses. The test greps `main.js` for `app\.\w+`, `dialog\.\w+`, `shell\.\w+` etc. and asserts each exists on the shim, so a future main.js change that adds an Electron call fails this test.
  - **`dpapi`:** `decryptString(encryptString('x'))==='x'` (Windows only; skip elsewhere).
  - **`engine-boot`:** spawn `node src/engine/engine-main.js` with a fake host in the test (writes the handshake with a temp `userData`, answers bridge methods with stubs). Expect an `engine.ready` event within 20 s, and `state:get` through the registry returns `{ok:true}` with `host:'app'`. Then send `host.quit`; the process exits 0 within 5 s.
- [ ] **Step 2:** Run the four tests. Expected: FAIL.
- [ ] **Step 3:** Implement as specified.
- [ ] **Step 4:** Run `npm test`. Expected: all pass. Run the new tests 3 times to check for flakiness.
- [ ] **Step 5:** Commit: `feat(studio): studio-engine host (electron shim over a stdio link to the app)`.

### Task 2.3: Renderer serving, `window.studio` over WebSocket, local security (Studio repo)

**Files:**
- Create: `desktop/studio/src/engine/renderer-server.js`, `desktop/studio/src/renderer/studio-shim.js`, `test/engine-renderer-server.test.js`
- Modify: `src/engine/engine-main.js` (start the server)

**Interfaces:**
- `createRendererServer({token, port:0, rendererDir, soundDirs:[...], registry, onPush}) → {port, close(), broadcast(channel, data)}`:
  - HTTP and `ws` on `127.0.0.1` only.
  - `GET /auth?t=<token>` sets `Set-Cookie: cf_t=<token>; HttpOnly; SameSite=Strict; Path=/` and returns `302 /index.html`. A wrong token returns 403.
  - Every other request needs the cookie and `Host == 127.0.0.1:<port>`. Any `Origin` header must equal `http://127.0.0.1:<port>`. Otherwise the response is 403.
  - Static files come from `src/renderer` only, with no path traversal (`path.resolve` must stay inside the folder).
  - When serving `index.html`, the server rewrites the CSP meta: it adds `connect-src ws://127.0.0.1:<port>` and `media-src 'self'`, and injects `<script src="/studio-shim.js"></script>` before the first app script.
  - `GET /sounds/<name>` serves files from the Sounds and Dashboard-sounds folders. Main's `file://` sound URLs are mapped by the shim to `http://127.0.0.1:<port>/sounds/<name>` for the bridge's player, and the bridge sends the cookie (see Task 2.10).
  - WS `/ws` needs the cookie plus the Origin check.
- **Messages on `/ws`:**
  - Client to engine: `{id, call, payload}`. Engine to client: `{id, result}`, where `result` is exactly what `handle()` returns.
  - Pushes are `{push, data}`.
  - `studio-shim.js` defines `window.studio = {call(channel, payload) → Promise, on(channel, fn) → unsubscribe}`, with the same allowlists as `preload.js`.
  - It reconnects with backoff of 0.5, 1, 2 and then 5 s, and shows the existing "connecting" state until connected.
- **Allowlist parity:** the test parses `src/preload/preload.js`, extracts the `CALLS` and `PUSHES` sets, and asserts `studio-shim.js` contains exactly those sets.

- [ ] **Step 1: Write the failing tests:**
  - auth cookie flow;
  - 403 for a wrong token, a wrong Host (`localhost:<port>`, `evil.test`), a wrong Origin, and a traversal path `/..%2Fmain%2Fmain.js`;
  - the CSP rewrite (output contains `connect-src ws://127.0.0.1:` and still contains `script-src 'self'`);
  - `state:get` call → result round trip;
  - a push reaches the client;
  - allowlist parity;
  - the token never appears in any logger output during the test (spy on the logger).
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Run `npm test`. Expected: pass.
- [ ] **Step 5:** Commit: `feat(studio): serve the Studio page to the app's dock with token, Host and Origin checks`.

### Task 2.4: Import Electron Studio settings, then land Studio and pin the engine (Studio repo, operations)

**Files:**
- Create: `desktop/studio/src/engine/import-electron.js`, `test/import-electron.test.js`, fixtures `test/fixtures/electron-import/`

**Interfaces:**
- `importElectronStudio({from: '%APPDATA%\\CertiFried Studio', to: userData, backupRoot, safeStorageDecrypt}) → {imported: string[], skipped: string[], notices: string[]}`.
  - It runs from `engine-main` before main.js loads, only when `to/settings.json` is missing and `from/settings.json` exists.
  - Before writing, it copies the app config root to `backupRoot\<yyyyMMdd-HHmmss>-before-studio-import`, keeping the newest 5 `*-before-*` folders, the same rule as the installer.
  - It copies `settings.json`, `Sounds\`, `Dashboard sounds\` and `voice\`. It never moves or modifies anything in `from`.
- **Secrets:**
  - Read `from\Local State`, take `os_crypt.encrypted_key` (base64, `DPAPI` prefix), `CryptUnprotectData` it to get the AES-256 key.
  - Each `secrets.json` value is in safeStorage format: `v10` + 12-byte nonce + ciphertext + 16-byte tag. Decrypt it with AES-256-GCM.
  - Re-encrypt it with `dpapi.encryptString` into `to\secrets.json`, using `config.js`'s on-disk format.
  - A value that fails is skipped and its name added to `notices`: "Re-enter <name> once in Studio".
- **Sound device:** if `settings.sound.outputDeviceId` is not `'default'`, look for `settings.sound.outputDeviceLabel`. If a label exists, keep it, and Task 2.10 matches it by label. If not, set the device to `'default'` and add the notice "Pick your sound output device again".
- **Voice mic:** set `settings.voice.obsSource = ''`, meaning use the default OBS mic (Task 2.9).

- [ ] **Step 1: Write the failing tests** with fixtures generated in the test:
  - build a `Local State` whose key is protected with real DPAPI, and a `secrets.json` encrypted with that key in the v10 format;
  - assert the imported secrets decrypt with `dpapi` to the originals;
  - assert `from` is byte-identical afterwards;
  - assert the backup folder was created and pruned to 5;
  - assert the second run does nothing;
  - assert a corrupt value gives a notice and the remaining values are imported.
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement, and call it from `engine-main`. Send notices to the renderer as `activity` entries after `engine.ready`.
- [ ] **Step 4:** Run `npm test`. Expected: pass.
- [ ] **Step 5:** Commit: `feat(studio): one-time import of Electron Studio settings and secrets into studio-engine`.
- [ ] **Step 6: Land on CertiFriedUtility `main`** (standing approval Q1):
  - In the server worktree, rebase onto `origin/main` and run `scripts/internal-git/scan-check.sh`.
  - Take the ship lock with `mkdir /home/death/cf-deploy/agent-ship.lock`.
  - `git push origin HEAD:main`, then `scripts/deploy.sh land <sha>`, then release the lock.
  - Then run `scripts/publish-github.sh --push`.
  - Record the public LiveBot commit that contains `desktop/studio/src/engine`.
- [ ] **Step 7: Build and publish Electron Studio 0.2.32** to the Studio feed, using the standard release flow in memory `reference_studio_release_build`. That carries Task 2.1's mutual exclusion. Before publishing, verify the packaged build starts and the mutex is claimed.

### Task 2.5: Package studio-engine into the app (app repo)

**Files:**
- Create: `certifried/engine/studio-pin.json` (`{"repo":"xXDeath420Xx/LiveBot","commit":"<sha from 2.4>","path":"desktop/studio"}`), `certifried/engine/node-pin.json` (`{"version":"22.x.y","sha256":"<from nodejs.org SHASUMS256.txt>"}`), `certifried/build/engine.mjs`, `certifried/build/engine-lib.mjs`, `certifried/build/engine-lib.test.mjs`
- Modify: `certifried/build/ours.json`, `certifried/build/package.mjs`, `.github/workflows/certifried-build.yaml`

**Interfaces:**
- `node certifried/build/engine.mjs --out out/engine` produces `out/engine/studio-engine/` with:
  - `node.exe`, verified against `node-pin.json`;
  - `app/` (Studio `package.json`, `src/`, `assets/`, and production `node_modules` from `npm ci --omit=dev`, with `electron`, `electron-builder` and `electron-updater` removed);
  - the helper executables Studio ships (whisper-server and its DLLs, BLE helpers, input-helper, silero model). The implementer follows how Studio's own build gets them (`desktop/studio/scripts`, `package.json` build config) and records it in the report.
- The package installs it at `<app>\studio-engine\`.
- `engine-lib.mjs` exports `checkNativeModules(dir) → {ok, failures[]}`. It runs `node.exe -e "require('koffi');require('node-hid');require('uiohook-napi');require('onnxruntime-node')"` under the bundled node.

- [ ] **Step 1: Write the failing tests:** the pin files parse; the tarball path filter only takes `desktop/studio/**`; the node digest check rejects a wrong hash; `checkNativeModules` reports a failure for a missing module.
- [ ] **Step 2:** Run `node --test certifried/build/engine-lib.test.mjs`. Expected: FAIL.
- [ ] **Step 3: Implement.**
  - The CI step runs after packaging. It runs Studio's own `npm test` with the bundled `node.exe` in `out/engine/studio-engine/app`. The dev dependencies for the tests are installed in a separate copy, so the shipped tree stays production-only.
  - It then runs `checkNativeModules`.
  - Add the `studio-engine/**` entries to `ours.json`.
- [ ] **Step 4:** Run the local tests, then a CI run without publishing. Expected: green; the package contains `studio-engine\node.exe`; native modules load.
- [ ] **Step 5:** Commit: `feat(package): bundle studio-engine (pinned Studio commit, verified Node 22)`.

### Task 2.6: Bridge supervision and host link (app repo)

**Files:**
- Create in `certifried/plugins/certifried-bridge/src/engine/`: `supervisor.{hpp,cpp}`, `host-link.{hpp,cpp}`, `frame.{hpp,cpp}`, `host-methods.{hpp,cpp}` (dispatch table), `backoff.{hpp,cpp}`
- Create tests: `tests/frame-test.cpp`, `tests/backoff-test.cpp`
- Modify: `src/plugin-main.cpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`

**Interfaces:**
- `cf::Frame` encode and decode match Task 2.2 byte for byte. `frame.cpp` and `backoff.cpp` go in `certifried-bridge-core` so they are unit-testable.
- `cf::Backoff{1s, 2s, 4s, 8s, 16s, 30s, 60s cap; reset after 300 s healthy}.next() → milliseconds`.
- `cf::Supervisor::start(EngineConfig)`:
  - `CreateJobObjectW` with `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`.
  - `CreateProcessW` for `<app>\studio-engine\node.exe app\src\engine\engine-main.js`, with `CREATE_SUSPENDED | CREATE_NO_WINDOW`, then `AssignProcessToJobObject`, then `ResumeThread`.
  - stdin, stdout and stderr are pipes. stderr lines go to `<config root>\logs\studio-engine-<date>.log`, and lines containing the token are refused before writing.
- **Handshake values:**
  - `userData` is `<config root>\studio` (portable mode: `config\studio`).
  - `token` is 32 random bytes from `BCryptGenRandom`, hex-encoded.
  - `obs` comes from `plugin_config\obs-websocket\config.json` (`server_port`, `server_password`).
- **Lifecycle:**
  - The engine starts on `OBS_FRONTEND_EVENT_FINISHED_LOADING`.
  - On exit, the bridge sends `host.quit`, waits 5 s, and then closes the job.
  - An unexpected exit restarts it after `Backoff.next()`. The dock shows "Studio is restarting…", and a non-modal notice appears only after 3 failures in 10 minutes.
  - Never touch outputs.
- `cf::HostMethods` registers handlers by name (Tasks 2.7–2.10 add them). An unknown method replies with `error {code:'unknown_method'}`.

- [ ] **Step 1: Write the failing unit tests:** frame round trip and partial frames; the oversize frame is rejected; backoff sequence and reset.
- [ ] **Step 2:** `ctest --test-dir build_x64/certifried/plugins -C RelWithDebInfo`. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Unit tests pass. In the smoke test (Task 2.12), add the check `engine-crash-while-output-active`: start a recording to a temp file in the smoke fixture, kill `node.exe` through the job's process list, check the recording keeps growing and the engine is back within 5 s, then stop.
- [ ] **Step 5:** Commit: `feat(bridge): supervise studio-engine in a job object with a framed stdio link`.

### Task 2.7: Studio dock, server docks, tray items (app repo)

**Files:**
- Create: `certifried/plugins/certifried-bridge/src/docks/{studio-docks.hpp,studio-docks.cpp}`, `src/tray/{tray-items.hpp,tray-items.cpp}`

**Interfaces:**
- On `engine.ready {httpPort}`:
  - `QCef *cef = obs_browser_init_panel()`.
  - `cef->init_browser()` and `cef->wait_for_browser_init()`.
  - Create the widget at `http://127.0.0.1:<port>/auth?t=<token>` with a dedicated `QCefCookieManager`, so the `cf_t` cookie lives in its own store.
  - `obs_frontend_add_dock_by_id("certifried-studio", "CertiFried Studio", widget)`.
  - A restarted engine on a new port re-navigates the same widget, so the dock is never re-created.
- `docks.set {docks:[{id, title, url}]}` creates or updates server web docks with ids `certifried-<id>`. Studio sends its chat, activity and controls dock URLs, taken from what `obs-docks.js` installs today; the implementer adds a `docks.set` call in engine-main that reuses `obs-docks.js`'s URL builder.
- `tray.set {items}`:
  - Find the main window's `QSystemTrayIcon` with `findChildren<QSystemTrayIcon*>()`, and insert a "CertiFried Studio" submenu above Exit, holding the items. The "Quit" item from Studio is dropped, because the app's own Exit quits.
  - If no tray icon exists, items go under Tools → "CertiFried Studio".
- `window.show` raises the main window and the Studio dock.

- [ ] **Step 1:** Add the smoke checks (Task 2.12): after load, a dock with id `certifried-studio` exists, its page title matches Studio's `<title>`, and `window.studio.call('state:get')` returns ok. The smoke drives this through obs-websocket `CallVendorRequest` to a test vendor `certifried-smoke`, which the bridge registers only when `CF_SMOKE=1`.
- [ ] **Step 2:** Run the smoke test locally on a packaged build. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Smoke passes.
- [ ] **Step 5:** Commit: `feat(bridge): Studio dock, server web docks and tray items`.

### Task 2.8: Native services: dialogs, prompt, clipboard, shortcuts, hotkeys, login item, deep links (app repo)

**Files:**
- Create in `certifried/plugins/certifried-bridge/src/services/`: `dialogs.cpp`, `prompt-dialog.cpp`, `clipboard.cpp`, `shortcut.cpp`, `hotkeys.cpp`, `login-item.cpp`, `link-pipe.cpp`, plus headers
- Create: `src/services/accelerator.{hpp,cpp}` (in core), `tests/accelerator-test.cpp`
- Modify: `certifried/build/rebrand-rules.json` (rule `D01`), `certifried/PATCHES.md`

**Interfaces:**
- `dialog.open {properties:['openDirectory'|'openFile'], filters?}` → `QFileDialog` over the main window → `{canceled, filePaths}`.
- `prompt.show {...}` → a `QDialog` that shows the same fields and buttons `prompt.js` renders; the implementer mirrors `prompt.js`/`prompt.html` exactly. The answer goes back as the result.
- `clipboard.write {text}` → `QGuiApplication::clipboard()->setText(text.left(2000))`.
- `shell.readShortcut {path}` → `IShellLinkW` + `IPersistFile` → `{target, args, cwd, description, icon, iconIndex}`.
- `hotkey.register {id, accelerator}`:
  - Parse the Electron accelerator with `cf::parseAccelerator(str) → {mods, vk}` (Ctrl, Alt, Shift, Super, CommandOrControl; F1–F24; A–Z; 0–9; numpad; media keys).
  - Register it with `RegisterHotKey` on a message-only window. `WM_HOTKEY` sends `hotkey.pressed {id}`.
  - A conflict replies with `{ok:false}`, matching Electron's false return.
- `app.setLoginItem {open}` writes or removes `HKCU\...\Run\CertiFriedStudioApp = "<exe>" --minimize-to-tray`.
- **Deep links:**
  - The bridge registers `HKCU\Software\Classes\certifried-studio` to `"<exe>" --cf-link "%1"` only when Electron Studio is not installed. Otherwise both register at sign-in time, and the latest wins: an `app:registerLinks` call from the app's Studio dock re-registers to the app.
  - Rule `D01` patches `frontend/obs-main.cpp`: when argv has `--cf-link <url>` and the single-instance mutex is already held, write the URL to `\\.\pipe\certifried-studio-app-link-<user SID>-<session id>` and exit 0 without the "already running" box. (As built: rules `D01`–`D03`, see `certifried/PATCHES.md`; the name is per user and logon session since Task 2.8 fix round 1.)
  - `link-pipe.cpp` serves that pipe and sends a `link {url}` event, which the shim delivers as `second-instance`.

- [ ] **Step 1: Write the failing tests:** accelerator parsing (`CommandOrControl+Shift+F13`, `Alt+Num5`, `MediaPlayPause`; invalid input → error); `rebrand.mjs --check` reports D01 applied with an exact count of 1.
- [ ] **Step 2:** Run ctest and `node --test certifried/**/*.test.mjs`. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Tests pass. Smoke: `shell.readShortcut` on a test `.lnk` that the smoke creates returns its target.
- [ ] **Step 5:** Commit: `feat(bridge): native dialogs, prompt, clipboard, shortcuts, global hotkeys, login item, deep links`.

### Task 2.9: Mic tap for voice commands (app repo)

**Files:**
- Create: `certifried/plugins/certifried-bridge/src/audio/mic-tap.{hpp,cpp}`, `src/audio/resampler.{hpp,cpp}` (core), `tests/resampler-test.cpp`

**Interfaces:**
- `mic.sources` → `[{id: source name, label: source name}]`. It lists sources whose output flags include `OBS_SOURCE_AUDIO`, from global audio channels 1–6 plus scene sources.
- `mic.start {deviceId}`:
  - `deviceId` is a source name. An empty name means the global "Mic/Aux" source if present, else the first `wasapi_input_capture`.
  - `obs_source_add_audio_capture_callback(src, cb, ctx, …)`, using the muted variant so the mic is heard even when muted in the mix. The implementer checks the 33.0.3 signature and records which variant it used.
  - The callback receives float planar audio at OBS's rate (`audio_output_get_sample_rate`) and passes it to `cf::Resampler(inRate, channels) → 16000 Hz mono Int16`. It emits type `0x02` frames of exactly 512 samples, with RMS `level` as float32 (same formula as `voice-worklet.js`).
  - It sends `mic.state {state:'on'}`.
- **State changes:**
  - A source removed or renamed (`source_destroy` or `source_rename` signals) sends `mic.state {state:'off', reason:'source_missing'}`.
  - The tap re-attaches when a source with that name appears again (`source_create` signal).
  - No frames for 3 s sends `mic.state {state:'error', reason:'DeviceLost'}`, which is today's watchdog reason.
- `mic.stop` removes the callback. The callback never blocks: it copies into a lock-free ring, and a worker thread writes frames.
- The engine side: the shim delivers frames as `voice:pcm` and `voice:level`, and `mic.state` as `voice:mic`.

- [ ] **Step 1: Write the failing tests** for `resampler-test`:
  - 48 kHz stereo 1 kHz sine in → 16 kHz mono out: 1 kHz is preserved within ±1 dB, and a 9 kHz tone is attenuated by ≥40 dB (anti-alias);
  - 44.1 kHz in works;
  - output frames are exactly 512 samples across arbitrary input chunk sizes.
- [ ] **Step 2:** Run ctest. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Tests pass. Smoke (CI): add a `ffmpeg_source` playing `certifried/tests/smoke/fixtures/voice-hello.wav` (a TTS WAV saying "hello"; generate with Windows SAPI in a fixture script and commit it) as the mic. Check `voice:mic on` and that ≥10 PCM frames reach the engine, counted by a smoke-only engine counter exposed through `CF_SMOKE`.
- [ ] **Step 5:** Commit: `feat(bridge): tap the OBS mic source for voice commands (16 kHz mono PCM16)`.

### Task 2.10: Native sound output (app repo)

**Files:**
- Create: `certifried/plugins/certifried-bridge/src/audio/sound-player.{hpp,cpp}`, `src/audio/wasapi-out.{hpp,cpp}`, `src/audio/tones.{hpp,cpp}` (core), `tests/tones-test.cpp`

**Interfaces:**
- `sound.devices` → `[{id: endpoint id, label: friendly name}]` from `IMMDeviceEnumerator` (render, active), plus `{id:'default', label:'Default'}`.
- `sound.play {id, src, volume, sinkId, sinkLabel?}`:
  - Decode with OBS's bundled FFmpeg (`avformat`, `avcodec`, `swresample` from the official package; link against the `.deps` FFmpeg used by the build). `src` is an `https://` URL, or the engine's `http://127.0.0.1:<port>/sounds/<name>` URL; the request carries the `Cookie: cf_t=<token>` header.
  - Play through WASAPI shared mode on the endpoint `sinkId`. If `sinkId` is unknown, match `sinkLabel` exactly. If that fails, use the default endpoint.
  - Volume is linear 0..1 as today. Up to 10 sounds overlap (Studio's limit), with mixing in float and a clamp.
  - Send `sound.started {id}`, then `sound.ended {id}` or `sound.error {id, reason}`, where `reason` is one of today's codes (`unsupported_or_missing_file`, `network_error`, `decode_error`, `playback_error`).
- **Device lost mid-play** (`AUDCLNT_E_DEVICE_INVALIDATED`): restart on the default endpoint and report `playback_error` once.
- `sound.stop {id|null}`.
- `sound.tone {...}`: the same tone shapes `audio.js` plays for `audio:pc-feedback` (the implementer copies the frequencies, durations and envelopes from `audio.js`), on the chosen device.
- In the engine shim (Studio repo, follow-up commit in the same task): the `audio:devices` reply includes `label`, and `sound.outputDeviceLabel` is saved with the id whenever the user picks a device. The shim passes `sinkLabel`.

- [ ] **Step 1: Write the failing tests:** `tones-test` checks the tone generator outputs the right frequencies and lengths (Goertzel check). Add a Studio-repo test that the saved device label persists.
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Tests pass. Smoke: `sound.play` of a fixture WAV to `default` reports `started` then `ended`. CI runners have no audio device, so that path must report `playback_error` cleanly. The smoke asserts started+ended **or** `playback_error`, never a hang or crash.
- [ ] **Step 5:** Commit: `feat(bridge): play Studio sounds natively to the chosen Windows device`.

### Task 2.11: obs-websocket loopback and password, app-side exclusion (app repo)

**Files:**
- Modify: `certifried/build/rebrand-rules.json` (rules `W01`, `M01`), `certifried/PATCHES.md`
- Create: `certifried/plugins/certifried-bridge/src/services/ws-config.{hpp,cpp}` (core), `tests/ws-config-test.cpp`

**Interfaces:**
- **Rule `W01`** patches `plugins/obs-websocket/src/websocketserver/WebSocketServer.cpp` so that both `listen(...)` calls bind `asio::ip::address_v4::loopback()`. When `plugin_config/obs-websocket/config.json` has `"cf_allow_lan": true`, it keeps the original behaviour.
- **Rule `M01`** patches `frontend/utility/platform-windows.cpp` next to the stock single-instance mutex:
  - If `OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\CertiFriedStudio-Electron")` succeeds, show `QMessageBox::warning("CertiFried Studio", "CertiFried Studio (the older app) is running. Quit it from its tray icon, then open this one.")` and exit.
  - Otherwise `CreateMutexW(L"Local\\CertiFriedStudio-App")` and hold it for the process lifetime.
- `cf::ensureWebsocketConfig(json) → json`, run in `obs_module_load`. The bridge loads before obs-websocket (alphabetical module order; the smoke verifies this). It sets `server_enabled=true` and `auth_required=true`. If `server_password` is empty, it sets a 24-character random alphanumeric password. It keeps `server_port`. It writes atomically.
- A Tools → "CertiFried Studio" → "Allow other devices to control the app (websocket)" checkbox toggles `cf_allow_lan`, effective after restart.

- [ ] **Step 1: Write the failing tests:** `ensureWebsocketConfig` cases (empty password → generated; existing password kept; auth off → on; port kept); `rebrand --check` reports W01 and M01 applied with exact counts.
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Smoke adds three checks:
  - (a) the websocket listener is on 127.0.0.1 only (`Get-NetTCPConnection -State Listen -OwningProcess <app pid>` local addresses are all `127.0.0.1`);
  - (b) the Electron mutex blocks start: the smoke creates `Local\CertiFriedStudio-Electron` itself, launches the app, expects exit and no window, then releases it;
  - (c) the generated password works.
- [ ] **Step 5:** Commit: `feat(app): websocket on 127.0.0.1 with a password, never alongside Electron Studio`.

### Task 2.12: Stage 2 smoke, installer test and beta (app repo)

**Files:**
- Modify: `certifried/tests/smoke/smoke.mjs` and `lib/*`, `certifried/tests/installer-test.ps1`, `certifried/tools/measure/measure.mjs`, `certifried/PATCHES.md`

- [ ] **Step 1: Wire every smoke check from Tasks 2.6–2.11 into `smoke.mjs`.** Also add:
  - no listener from `certifried-studio.exe` or its job's `node.exe` on a non-loopback address;
  - after a graceful app exit, no `node.exe` from the job remains (checked within 10 s).
- [ ] **Step 2: Installer test:**
  - with a fake `%APPDATA%\CertiFried Studio` fixture (`settings.json`, `Local State`, `secrets.json` made by the test with DPAPI and the v10 format), the first app start imports into `certifried-studio-app\studio\`;
  - the Electron folder stays byte-identical;
  - a backup `*-before-studio-import` exists.
- [ ] **Step 3:** Run a CI build with `publish=true`. Expected: all green, and the beta `v33.0.3-cf.<n>` is published with 3 assets.
- [ ] **Step 4:** Commit any test fixes. Add a PATCHES release-log line.

### Task 2.13: Stage 2 owner-PC acceptance (operations)

**Steps** (owner-PC rules apply; Q1/Q2 answers):
- [ ] **Step 1:** Confirm the owner is not live (Studio live-state and no active OBS output). Quit Electron Studio from its tray. Update the installed beta to the stage 2 beta through the app's updater.
- [ ] **Step 2:** Start the app.
  - Verify the import: pairing still "connected" as the same device, sounds list, automations.
  - Verify `secrets.json` in `certifried-studio-app\studio\` decrypts.
  - Verify `%APPDATA%\CertiFried Studio` is byte-identical before and after.
- [ ] **Step 3: Checklist.** Every Studio tab opens in the dock. Run the voice TTS harness from the voice PC-control work (scratchpad `voice-live\harness.js`, adapted to play into a virtual mic source in the app) for 20 phrases. Then:
  - sounds play to the chosen device;
  - Voicemeeter volume works;
  - lights `test`, heart rate panel and hotkeys work;
  - the "close CertiFried Studio" voice command is refused;
  - engine crash recovery works.

  Record PASS/FAIL per item in `certifried/measurements/README.md`.
- [ ] **Step 4:** Run `node certifried/tools/measure/measure.mjs --duration 1200 --require-ram-below 5734.8 --label stage2-idle` with the Studio dock open. Commit the result JSON.
- [ ] **Step 5:** Quit the app. Restart Electron Studio (WMI). Verify it is running and connected. Append the ledger line.

---

## STAGE 3: Performance guard

### Task 3.1: guard-core: tier table, recommendations, findings (app repo)

**Files:**
- Create: `certifried/plugins/performance-guard/` with `CMakeLists.txt`, `src/core/{pc-facts.hpp,tiers.hpp,tiers.cpp,findings.hpp,findings.cpp}`, `tests/{tiers-test.cpp,findings-test.cpp}`
- Modify: `certifried/plugins/CMakeLists.txt`, `certifried/build/ours.json` (`obs-plugins/64bit/performance-guard.dll`)

**Interfaces:**
- **`PcFacts`**:

  ```
  {gpuVendor: nvidia|amd|intel|other, gpuName, vramMB, cpuCores, cpuThreads, ramMB,
   encoders: set{nvenc_h264, nvenc_hevc, nvenc_av1, amf_h264, amf_hevc, amf_av1,
                 qsv_h264, qsv_hevc, qsv_av1, x264}}
  ```

- **`recommend(PcFacts) → Recommendation`**, where Recommendation is `{tier: 1..4, encoder, canvas WxH, output WxH, fps, downscaleFilter, bitrateKbps, reasons[]}`:
  - Tier 4 (top): VRAM ≥ 10 GB and a hardware AV1 or HEVC encoder.
  - Tier 3: VRAM ≥ 6 GB and any hardware encoder.
  - Tier 2: any hardware encoder.
  - Tier 1: x264 only.
  - Defaults: 1080p60 at 6000 kbps (tiers 3–4); 1080p30 at 4500 (tier 2); 720p30 at 3000 (tier 1); Lanczos on tier ≥3, bicubic below.
  - The encoder is always hardware first, in vendor order.
  - Each `reasons[]` entry is a plain sentence.
- **`analyze(StatsWindow) → Finding[]`**:
  - StatsWindow: 10 s of 1 Hz samples of `{renderLagged, renderTotal, encodeSkipped, encodeTotal, netDropped, netTotal, avgFrameTimeNs, frameIntervalNs, gpuUtil, gpuTempC, vramUsedMB, vramBudgetMB, browserSourcesActive}`.
  - Findings (with `id`, `severity`, `text`, `fixIds[]`), each triggered when its condition holds for ≥5 of 10 samples:
    - `render_lag` when lagged/total > 1%;
    - `encode_overload` when skipped/total > 1%;
    - `network_drop` when dropped/total > 0.5%;
    - `gpu_saturated` when gpuUtil ≥ 95% and render_lag is present;
    - `vram_pressure` when used/budget ≥ 90%;
    - `gpu_hot` when gpuTempC ≥ 83 (NVIDIA) or ≥ 90 (others), or when it rises ≥ 8 °C in 10 min;
    - `many_browser_sources` when ≥ 4 are active.

- [ ] **Step 1: Write the failing tests:** one test per tier boundary (e.g. 6 GB with NVENC → tier 3; 4 GB with QSV → tier 2; x264 only → tier 1), and one per finding threshold, including a no-false-positive case for each.
- [ ] **Step 2:** Run ctest. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Tests pass.
- [ ] **Step 5:** Commit: `feat(guard): tier table and findings core`.

### Task 3.2: Probes: PC facts, live stats, Windows checks (app repo)

**Files:**
- Create in `certifried/plugins/performance-guard/src/probes/`: `dxgi-probe.cpp` (adapter, VRAM, `QueryVideoMemoryInfo`), `pdh-gpu.cpp` (PDH `\GPU Engine(*)\Utilization Percentage`, summed per adapter LUID), `nvml.cpp` (dynamic `nvml.dll`, temperature only; absent → "not available"), `encoders.cpp` (`obs_enum_encoder_types`, plus a test-create of each hardware encoder with a minimal config), `windows-checks.cpp` (HAGS `HKLM\SYSTEM\CurrentControlSet\Control\GraphicsDrivers\HwSchMode`, Game Mode `HKCU\Software\Microsoft\GameBar\AutoGameModeEnabled`, power plan `PowerGetActiveScheme`, Game DVR `HKCU\System\GameConfigStore\GameDVR_Enabled`, free space on the recording path, driver version from DXGI `CheckInterfaceSupport` UMD version), `obs-stats.cpp` (the libobs stat calls from "Facts")
- Test: `tests/windows-checks-test.cpp` (parsing helpers only)

**Interfaces:**
- `PcFacts probeFacts()`.
- `StatsSample sampleStats()`.
- `std::vector<WinCheck> windowsChecks()`, where WinCheck is `{id, ok, text, settingsUri}` with `ms-settings:` links:
  - HAGS → `ms-settings:display-advancedgraphics`
  - Game Mode → `ms-settings:gaming-gamemode`
  - Game DVR → `ms-settings:gaming-gamebar`
  - power plan → `ms-settings:powersleep`
  - disk → `ms-settings:storagesense`
- Every probe is read-only and fails soft: a probe that errors reports "not available" and never throws into OBS.

- [ ] **Step 1:** Write the failing tests: `ms-settings` mapping; free-space percentage math; driver-version formatting from a `LARGE_INTEGER`.
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Tests pass. Smoke: the guard logs one `[performance-guard] facts …` line with a non-empty GPU name. On the CI runner (WARP) it is vendor `other`, which is acceptable.
- [ ] **Step 5:** Commit: `feat(guard): read-only probes for PC facts, live stats and Windows settings`.

### Task 3.3: Live monitor, status dock, notices, fixes (app repo)

**Files:**
- Create in `certifried/plugins/performance-guard/src/`: `monitor.cpp`, `ui/status-dock.cpp`, `ui/notices.cpp`, `fixes.cpp`, `optional-sources.cpp`
- Create test: `tests/fixes-test.cpp` (live-safety rules in core)

**Interfaces:**
- `Monitor` samples once per second on a worker thread, keeps a 10 s window, runs `analyze`, and posts findings to the UI thread.
- **Status dock** "Performance" (`obs_frontend_add_dock_by_id("certifried-performance", …)`):
  - shows a green, amber or red line, the current findings with their text, and the Windows checks;
  - each fix appears as a button with a one-line explanation.
- **Notices** are non-modal: one per finding id per 10 minutes.
- **`Fix`** is `{id, liveSafe: bool, apply(), revert()}`:
  - Live-safe fixes:
    - `lower_bitrate_10` (`obs_encoder_update` bitrate, only if the encoder reports dynamic bitrate support);
    - `hide_optional_sources` (hides scene items whose source has private setting `cf_optional=true`; the user marks them through a source context-menu entry "Optional when the PC is struggling");
    - `browser_fps_cap` (sets fps 30 and `shutdown` when not visible on browser sources, with saved originals for revert).
  - Fixes that are **never** applied while `obs_frontend_streaming_active() || obs_frontend_recording_active()`: `switch_encoder`, `lower_output_res`, `lower_fps`. While live, these show "available after you stop".
  - `canApply(fix, live) → bool` lives in core for tests.
- **Auto mode** is opt-in (`Tools → Performance guard → Auto-fix while live`, default off). It applies only live-safe fixes, one step per 30 s while a finding persists, and reverts them in reverse order after 5 minutes clean.

- [ ] **Step 1:** Write the failing tests: `canApply` matrix (live, not live) × each fix; auto-mode step and revert ordering with a fake clock.
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Tests pass. Smoke: the dock exists; while the smoke records, `canApply(switch_encoder)` is false, verified through the `CF_SMOKE` vendor request.
- [ ] **Step 5:** Commit: `feat(guard): live monitor, status dock, notices and live-safe fixes`.

### Task 3.4: GPU priority, elevated start, per-machine install, plugins, diagnostics (app repo)

**Files:**
- Create: `certifried/plugins/performance-guard/src/elevation.cpp`, `src/plugins-view.cpp`, `certifried/plugins/certifried-bridge/src/services/diagnostics.cpp`, `src/services/scrub.{hpp,cpp}` (core), `tests/scrub-test.cpp`
- Modify: `certifried/installer/certifried-studio.iss` (`PrivilegesRequiredOverridesAllowed=dialog commandline`, per-machine dir `{autopf}\CertiFried Studio App`)

**Interfaces:**
- **Elevation:**
  - If the log line "D3D11 GPU priority setup success" is absent and `render_lag` was seen, the dock shows a plain explanation and a "Restart elevated" button.
  - The button is disabled while live. It runs `ShellExecuteW("runas", exe)`, then gracefully closes the app.
  - Never create a scheduled task or any silent elevated launch.
- **Plugins view** (spec 10.4) lists third-party modules (from `obs_enum_modules`, outside the app folder) with their declared OBS version (`obs_get_module_*` / module info). It flags any module named in the last 3 crash logs in `<config root>\crashes`.
- **Diagnostics** (Help → "Create diagnostics file"):
  - Writes a zip to the Desktop with: the last 3 OBS logs, the last 3 studio-engine logs, `[performance-guard]` stats, GPU, driver and Windows version, and the module list.
  - Every text file passes through `cf::scrub(text, secrets[], privacyWords[]) → text`, which removes stream keys (`key=`, `rtmp(s)://…/<key>`), the websocket password, the engine token, `secrets.json` values (decrypted only to match, then dropped), and the privacy-guard words from Studio settings.

- [ ] **Step 1:** Write the failing `scrub-test`: each secret kind is removed; unrelated text is untouched; privacy words are matched case-insensitively and as whole words.
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Tests pass. The installer test adds a per-machine install case (`/ALLUSERS` on the CI admin runner): the path is under Program Files and uninstall is clean.
- [ ] **Step 5:** Commit: `feat(guard): GPU priority explanation, elevated restart, plugins view, diagnostics zip`.

### Task 3.5: Stage 3 beta and owner-PC acceptance

- [ ] **Step 1:** CI publish. Expected: green, and the beta is published.
- [ ] **Step 2:** On the owner's PC (not live): update the beta.
  - Check the Performance dock shows facts for the RTX 5080 (vendor nvidia, VRAM ~16 GB, nvenc_av1 present, tier 4).
  - Check the temperature reads from NVML and the Windows checks list the PC's real settings.
  - Create a diagnostics zip and grep it for the websocket password and stream key; expect none.
- [ ] **Step 3:** Run the 20-minute unattended measurement with `--label stage3-idle`. Commit the result. Restore Electron Studio as in Task 2.13 Step 5.

---

## STAGE 4: First run and installer polish

### Task 4.1: First-run wizard (app repo)

**Files:**
- Create: `certifried/plugins/certifried-bridge/src/firstrun/{wizard.cpp,import-obs.cpp,import-studio.cpp,tier-page.cpp,recording-page.cpp}`
- Modify: `certifried/build/rebrand-rules.json` (rule `F01`: in `OBSBasic::OBSInit`, where OBS starts its auto-config wizard on first run, call `obs_frontend` event hook `cf_first_run` instead when the bridge is loaded; the implementer finds the exact first-run branch in 33.0.3 and pins the rule count), `certifried/PATCHES.md`

**Interfaces:**
- Runs once, when `user.ini [General] FirstRun=true`.
- **Pages:**
  1. "Bring over your OBS Studio setup": copy, never move. It reuses the same file list as the installer's `CopyObsSettings` through robocopy with the same `/XD` cache exclusions, and the same scripts path rule. It also offers third-party plugins found in stock OBS's program folder `obs-plugins\64bit` (copy to `C:\ProgramData\obs-studio\plugins\<name>\bin\64bit`, per spec 10.4; only plugins not already there).
  2. "Bring over CertiFried Studio": runs Task 2.4's import through an engine method `import.electron`.
  3. "Best settings for this PC": `recommend()` from Task 3.1, with the reasons, and Apply or Skip. It never overwrites an imported profile without this explicit Apply.
  4. "Recordings": if the imported profile records to plain MP4, offer hybrid MP4 (spec 10.3).
- Before any import, back up the config root (`*-before-first-run`, keep 5).
- Safe mode text (spec 10.3): the frontend's safe-mode prompt gets a CertiFried explanation line through the locale rule `L03`.

- [ ] **Step 1:** Write the failing tests: core helpers for plugin-copy selection (skip existing; only folders with a `.dll`); the MP4 detection from profile ini text.
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Tests pass. The installer test gets a fresh-profile run: the wizard opens; a scripted CI run with `CF_SMOKE_WIZARD=accept-all` completes and imports the fixtures.
- [ ] **Step 5:** Commit: `feat(app): first-run wizard (OBS and Studio import, PC tiering, recording format)`.

### Task 4.2: Lean module presets and the disabled-module notice (app repo)

**Files:**
- Create: `certifried/plugins/performance-guard/src/modules.cpp`, `src/core/module-presets.{hpp,cpp}`, `tests/module-presets-test.cpp`

**Interfaces:**
- `lowTierDisabled(tier) → set<string>`:
  - Tier 1–2: `decklink`, `decklink-captions`, `decklink-output-ui`, `aja`, `aja-output-ui`, `obs-vst`, `obs-webrtc`, `frontend-tools` (scripting).
  - Tier 3–4: none.
  - The implementer confirms each module name against the package's `obs-plugins\64bit` and logs the final list in PATCHES.
- Applied through the Plugin Manager's own config only on first-run tiering Apply. The user can re-enable modules in Plugin Manager.
- On scene collection load, a source whose type id belongs to a disabled module shows a notice: "Scene '<s>' uses <module>, which is turned off. Turn it back on in Tools → Plugin Manager."

- [ ] **Steps 1–5:** follow the same TDD pattern: preset tests; the notice text test with a fixture collection JSON. Commit: `feat(guard): lean module presets on low tiers and a clear notice for disabled modules`.
- **Ruling (2026-12-13, option C):** the lean preset is dropped. In 33.0.3 every first-party module is a core module, which the Plugin Manager never lists (`PluginManager.cpp:42`) and libobs never skips (`obs-module.c:502`), and `obs.dll` is the official one. Only the disabled-module notice is built (for modules the person turned off in Plugin Manager), in `src/core/module-notices.{hpp,cpp}` and `src/modules.{hpp,cpp}`; no `lowTierDisabled`, nothing applied at tier Apply. No `core\` module folder may ever be removed (load stops at the first missing core module). See PATCHES.md "Plugin Manager and first-party modules". Commit: `feat(guard): a clear notice when a scene uses a module turned off in Plugin Manager`.

### Task 4.3: Installer and docs polish (app repo)

**Files:**
- Modify: `certifried/installer/certifried-studio.iss`, `certifried/README.md`
- Create: `certifried/docs/user-guide.md`

**Interfaces:**
- **Installer pages:**
  - Welcome: a SmartScreen line, "Windows may show 'Windows protected your PC'. Click More info → Run anyway. CertiFried Studio is free and not code-signed."
  - Licence: AGPL, with "Built on OBS Studio" attribution only as BRANDING.md's trademark check allows.
  - Uninstall: a checkbox "Remove my settings", unchecked by default. When ticked, delete `%APPDATA%\certifried-studio-app`. Never touch `%APPDATA%\obs-studio` or `%APPDATA%\CertiFried Studio`.
- The portable zip gets the same engine and guard, and `portable_mode.txt` keeps everything under `config\`.
- **Electron Studio retirement (Q4):** after stage 5 acceptance, the updates dialog shows a one-time "Remove the older CertiFried Studio?" with Remove or Keep. Remove runs its uninstaller with `/S` only after the user clicks Remove.
- `user-guide.md` covers install, the first run, the Studio dock, voice mic choice, sounds, the performance dock, diagnostics, rollback and the Veyra source. Plain words.

- [ ] **Steps:** installer-test asserts (Remove-my-settings off keeps the folder; on deletes only that folder); the doc has no TBD; CI publish of the beta. Commit: `feat(installer): SmartScreen help, remove-my-settings, user guide`.

### Task 4.4: Stage 4 acceptance

- [ ] On the owner's PC: run the **portable** beta from a scratch folder (`%TEMP%\cf-portable-test`), so the owner's install is untouched. Walk the wizard with accept-all, and check that the imports land in the portable `config\`, the stock OBS folder is byte-identical, and the Electron folder is byte-identical. Close it, delete the scratch folder, and record the results.

---

## STAGE 5: Veyra inside the app

### Task 5.1: Shared-texture output sink (Veyra fork)

**Files:**
- Create: `src/engine/SharedTextureOutput.cpp`, `include/veyra/engine/SharedTextureOutput.h`, `include/veyra/engine/SharedFrameHeader.h`, `tests/unit/SharedTextureOutputTests.cpp`
- Modify: `CMakeLists.txt` (`veyra_engine` sources and the test target), `include/veyra/engine/EngineController.h`, `src/engine/EngineController.cpp` (add the sink to the fanout with `setSharedOutput(bool)`, like `setVirtualCamera`)

**Interfaces:**
- **`SharedFrameHeader`** is a POD in named shared memory `Local\CertiFriedVeyra-<session>`, where `<session>` is a 16-hex random id passed on the command line (Task 5.2):

  ```
  {uint32 magic='CFVY', version=1, width, height, dxgiFormat (always R8G8B8A8_UNORM),
   LUID adapterLuid, uint64 frameCounter, uint32 latestSlot, uint32 readerSlot (consumer-owned),
   uint64 fenceValue[3], uint32 producerAlive (pid), uint32 status (0 ok, 1 no_signal, 2 device_busy, 3 error),
   char statusText[128]}
  ```

- **Textures:**
  - Three textures created with `D3D12_HEAP_FLAG_SHARED`, named `Local\CertiFriedVeyraTex<i>-<session>` via `CreateSharedHandle(..., name)`. They use `D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS` if required for the cross-API open; the implementer verifies it against the D3D12 docs and the `Rdna3NrBackend` pattern.
  - One shared fence, `Local\CertiFriedVeyraFence-<session>`.
- **`record(list, frame)`:**
  - Choose a slot that is neither `latestSlot` nor `readerSlot`.
  - If the frame is not R8G8B8A8, convert it with a small compute or blit pass to SDR R8G8B8A8. The headless mode forces SDR (`forceSdrPreview`), so the conversion path only covers HDR fallback, and HDR→SDR is a clamp, not tonemapping (documented).
  - Copy into the slot and keep the frame size.
- **`submitted(fence, value)`:** a worker thread waits for `fence` to reach `value` (`SetEventOnCompletion`), then calls `sharedFence->Signal(++counter)` from the CPU. It writes `fenceValue[slot]=counter`, `latestSlot=slot`, `frameCounter=counter`. This order keeps the publish atomic.
- **`discarded()`** releases the chosen slot.
- Generated (frame-gen) frames are published as well, so the consumer sees the full frame-gen rate.

- [ ] **Step 1:** Write the failing tests, using WARP D3D12 and a D3D11 device on WARP in the same process to simulate the consumer:
  - after `record`+`submitted` of a known solid-colour texture, opening the named texture via `ID3D11Device1::OpenSharedResourceByName` and the fence via `ID3D11Device5::OpenSharedFence` and waiting reads that colour;
  - the slot choice never equals `readerSlot`;
  - the header `magic`/`version`/LUID are right;
  - the destructor closes all named objects, so re-opening the name fails.
- [ ] **Step 2:** Build and run `veyra_shared_output_tests`. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Tests pass on the local GPU and on WARP.
- [ ] **Step 5:** Commit: `feat(engine): shared-texture output for the CertiFried Studio source`.

### Task 5.2: Headless Veyra executable (Veyra fork)

**Files:**
- Create: `apps/veyra-headless/main.cpp`, `apps/veyra-headless/HeadlessControl.cpp`/`.h`, `tests/integration/HeadlessTests.cpp`
- Modify: `CMakeLists.txt` (target `veyra_headless`, WIN32 subsystem, links `veyra_engine` only, **no Qt**), `.github/workflows/windows-build.yml` (build and stage `veyra-headless.exe` into the portable zip), `CERTIFRIED_CHANGES.md`

**Interfaces:**
- **Command line:** `veyra-headless.exe --session <16hex> --control-port 0 [--data-dir <dir>]`.
  - The token comes from stdin as one line (never in argv).
  - It prints one JSON line `{"ready":true,"port":<p>}` on stdout.
  - stdout then closes; logs go to `<dataDir>\headless.log`, never containing the token.
- **Startup:**
  - Create a hidden, non-zero (1280x720) top-level popup HWND with a message pump.
  - Load capture preferences and the preset library through `PlayerUiFacade` and `CapturePreferenceStore`. Read `lastSource` from `qml-preferences.v1.json` read-only, with a small JSON reader.
  - Force `forceSdrPreview=true`.
  - Enable `setSharedOutput(true)`.
  - If a GUI Veyra instance holds the profile lock (`ProfileInstance`), set status `device_busy` with the text "Veyra's window is open. Close it to use Veyra inside CertiFried Studio." and do not open the device.
- **Control:** HTTP on 127.0.0.1 with `Authorization: Bearer <token>`. Host must be `127.0.0.1:<port>`. Routes:
  - `GET /status` → `{state, device, preset, fps, width, height, statusText}`
  - `GET /devices` → capture devices
  - `GET /presets` → names
  - `POST /start {device?, preset?}`
  - `POST /stop`
  - `POST /preset {name}`
  - `POST /quit`
  - Settings changed here are saved to Veyra's own preference files, so the GUI sees them.
- **Exit:** if the parent process dies (`--parent-pid <pid>`, waited on with a handle), stop and exit within 2 s.

- [ ] **Step 1:** Write the failing integration tests (WARP, with a test pattern source; the implementer uses whatever synthetic source the existing integration tests use):
  - start → `/status` shows `running` within 10 s;
  - shared frames counter advances;
  - `/stop` → counter stops;
  - a wrong token → 401;
  - a wrong Host → 403;
  - the parent-pid exit works.
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Tests pass locally and in fork CI (`gh workflow run windows-build.yml --repo xXDeath420Xx/Veyra-NRVideo --ref certifried-headless`).
- [ ] **Step 5:** Commit: `feat(headless): windowless Veyra controlled over a local token API`.

### Task 5.3: Veyra pin, packaging and upstream sync (both repos)

**Files:**
- Create: `certifried/engine/veyra-pin.json` (`{repo, runId|tag, asset, sha256}`), `.github/workflows/certifried-veyra-watch.yaml` in the **Veyra fork**
- Modify: `certifried/build/engine.mjs` (fetch the pinned `veyra-headless.exe` only, not the whole Veyra; see Q5), `certifried/build/ours.json`

**Interfaces:**
- The app ships only `veyra-headless\veyra-headless.exe` plus the non-NVIDIA DLLs it links (Qt-free; the list comes from `dumpbin /dependents`, ignoring `api-ms-win-*`).
- At runtime the bridge runs it **with the working directory and DLL search path set to the user's Veyra install version folder** (found via Veyra's `current-version.txt`, or picked once by the user). The NGX, FidelityFX and XeSS runtimes therefore come from the user's install, and none are redistributed.
- If the user has no Veyra install, the source says "Install Veyra to use this" with a link to the official Veyra releases page.
- **The fork's watcher**, a daily workflow:
  - When upstream `Likely7/Veyra-NRVideo` has a new release tag, rebase `certifried` onto it in `sync/<tag>`.
  - On conflict, open an issue and stop.
  - Otherwise build and run the tests. On green, publish a fork prerelease `certifried-<tag>-<n>`.
  - The app's watcher is updated to bump `veyra-pin.json` in a `sync/veyra-<tag>` branch and run the normal app build (spec 6.7).
- After this task, merge `certifried-headless` into `certifried` (fast-forward) in the fork.

- [ ] **Steps:** tests for the pin parser and digest check; a fork watcher dry run with `workflow_dispatch` (expected: "up to date"); merge the branch; commit both repos.

### Task 5.4: veyra-source plugin (app repo)

**Files:**
- Create: `certifried/plugins/veyra-source/` with `CMakeLists.txt`, `src/plugin-main.cpp`, `src/veyra-source.cpp`, `src/veyra-control.cpp` (HTTP client to the headless control API), `src/core/header-check.{hpp,cpp}`, `tests/header-check-test.cpp`
- Modify: `certifried/plugins/CMakeLists.txt`, `certifried/build/ours.json`, the bridge supervisor (supervise `veyra-headless.exe` in the same job object, using Task 2.6's backoff)

**Interfaces:**
- **Source type** `certifried_veyra_source`, display name "Veyra (enhanced capture)", flags `OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW`.
- **Activation:**
  - On `activate` (shown on program or preview), ask the bridge to start veyra-headless if it is not running (session id and token generated by the bridge), then `POST /start`.
  - On `deactivate`, wait 10 s (configurable), then `POST /stop`. The process keeps running for fast resume and quits after 5 minutes idle.
- **`video_render`:**
  - Open the header (once per session).
  - Check `magic`, `version` and that `adapterLuid` equals OBS's adapter LUID (`gs_get_device_obj` → `IDXGIDevice` → adapter → LUID). A mismatch shows the status text "Veyra is using a different graphics card than CertiFried Studio".
  - Open the 3 named textures and the fence on OBS's D3D11 device (`ID3D11Device1::OpenSharedResourceByName`, `ID3D11Device5::OpenSharedFence`).
  - Each frame: read `latestSlot`, write it to `readerSlot`, `ID3D11DeviceContext4::Wait(fence, fenceValue[slot])`, then `CopyResource` into the source's own `gs_texture` (created with `gs_texture_create`, size from the header; its `ID3D11Texture2D` comes from `gs_texture_get_obj`), and draw it.
- **When there is no fresh frame for 500 ms, or `producerAlive` is gone:**
  - draw the last frame;
  - after 2 s, draw a dark status frame with the header's `statusText` or "Veyra stopped";
  - release all handles and retry opening every 2 s.
- **Properties:** device (from `/devices`), preset (from `/presets`), "Keep Veyra running when hidden" (default off), and a status line.
- **Gating (spec 6.5):**
  - The source type is listed always.
  - Properties show "Not available on this PC" when no Veyra install is found or the guard's facts show no supported path (NVIDIA RTX with NGX runtimes present in the install, an AMD or Intel GPU with FidelityFX or XeSS present).
  - When the guard's latest window has `gpu_saturated` or `vram_pressure`, the status shows "Your PC is already at its limit; Veyra may cause dropped frames".

- [ ] **Step 1:** Write the failing tests:
  - `header-check` (magic, version, LUID mismatch, stale producer);
  - a D3D11-side test of the open+wait+copy against a test producer, reusing the fork's Task 5.1 test helper compiled into a small test exe here;
  - Review Focus 5 cases: producer killed mid-frame → handles released, no crash, status frame shown.
- [ ] **Step 2:** Run. Expected: FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Tests pass. Smoke: with the test producer exe running, add the source to a scene, render 60 frames, and check the source size equals the header size and no errors are logged.
- [ ] **Step 5:** Commit: `feat(veyra-source): show headless Veyra's frames through shared GPU textures`.

### Task 5.5: Stage 5 beta, owner-PC switch-over, final acceptance

- [ ] **Step 1:** CI publish. Expected: green.
- [ ] **Step 2:** On the owner's PC (not live), per Q6:
  - Quit Electron Studio from the tray, close the Veyra window gracefully, and update the app.
  - In the app's IN-GAME scene, add "Veyra (enhanced capture)" above the old "Video Capture Device" item (Veyra Virtual Camera), sized like it, and hide the old item.
  - Turn on "start Veyra with the app".
  - Back up the app's scene collection first, as `*-before-veyra-source`.
- [ ] **Step 3:**
  - Verify 1440p output from 1080p60 Cam Link with SR+FG 2X, about 120 fps in the source, as in Veyra's own settings.
  - Measure `veyra-headless` GPU time against the old Veyra window from its log.
  - Run the 20-minute unattended measurement with `--label stage5-idle`.
- [ ] **Step 4:** If any check fails:
  - restore the scene backup and leave the old Veyra setup working;
  - record the failure;
  - fix it in a new task;
  - never leave the owner without working capture.
- [ ] **Step 5:** Final whole-branch review across stages 2–5 (most capable model), then the fix wave per the SDD final-review reference.
- [ ] **Step 6:**
  - Leave the app on the final beta, with Electron Studio restored and running as found unless the owner switched.
  - Write the owner's checklist for the one real-game measurement in `certifried/measurements/README.md`.
  - Report "ready to promote" (Q7).
