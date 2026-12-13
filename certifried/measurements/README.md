# Measurements

Performance measurement log for CertiFried Studio runs.

| date | label | durationS | renderSkippedPct | outputSkippedPct | recordSkippedPct | avgFrameRenderMs | totalAvgPrivMB | file |
|------|-------|-----------|------------------|------------------|------------------|------------------|----------------|------|
| 2026-12-10 | baseline-stock-obs | 1196.4 | 0 | 0 | 0 | 1.569 | 5734.8 | 2026-12-10-baseline-stock-obs.json |
| 2026-12-12 | stage2-idle | 1199.8 | 0 | 0 | n/a | 1.249 | 4575.8 | 2026-12-12-stage2-idle.json |
| 2026-12-13 | stage3-idle | 1193.1 | 0 | 0 | n/a | 1.162 | 4646.5 | 2026-12-13-stage3-idle.json |

## Stage 1 owner acceptance (plan Task 11), 2026-12-11

Run on the owner's PC while the owner was away (owner said yes to the beta acceptance). Steps that need the owner at the PC (3, and the game part of 4) were not done. Nothing was promoted.

| step | result | evidence |
|------|--------|----------|
| 1 install beta | PASS | `CertiFried-Studio-33.0.3-cf.30-Setup.exe` sha256 `02e8779e…5276` = release digest. Per-user silent install `/VERYSILENT /SUPPRESSMSGBOXES /TASKS="copyobs"`: settings copied, `installed.json` written, VC++ check OK. The app opened as `CertiFried Studio 33.0.3 - Profile: Default - Scenes: Default` with all 7 scenes, 71 sources, 5 audio devices and the Lua script, matching stock OBS's log warnings. `%APPDATA%\obs-studio` was byte-identical (8507 files) before, during and after. |
| 2 Electron Studio | PASS | Studio 0.2.31 went from "unreachable" to `connected … OBS 33.0.3, WebSocket 5.7.6` 1 s after the app started. Tray: "CertiFried: Connected · OBS: Connected". The scene switch IN-GAME → Full Cam → IN-GAME was sent **directly over obs-websocket** (127.0.0.1:42069, copied password), not from the Studio UI, with all outputs inactive. Studio relayed it: the Activity dock showed "OBS switched to IN-GAME". |
| 3 20-min recording + compare | NOT DONE | owner away (needs No Asteroids session) |
| 4 anti-cheat game capture | PARTIAL | No game run. graphics-hook, inject-helper, get-graphics-offsets and virtualcam modules are the official OBS-Project-signed files; `win-capture.dll` is ours, unsigned, per R28. Not elevated: the log shows `D3D11 GPU priority setup failed (not admin?)`, as expected. The elevated check needs the owner. Virtual camera: the installer saw stock OBS's camera already registered, so the task is disabled. Not registered, since that needs UAC. Our app lists "OBS Virtual Camera" as a capture input (the known stage-4 item). |
| 5 update path | PARTIAL | Channel set to Beta in Tools → CertiFried updates…. Beta `v33.0.3-cf.31` published (run 48775535544, docs-only commit). "Check now" downloaded it in 5 s, hash verified, and showed "ready and installs when you close the app". On close the installer ran silently and DisplayVersion became 33.0.3-cf.31. **The app did not restart by itself** (see below). When relaunched by hand it loaded cf.31 and cleaned up `pending\`. "Roll back to 33.0.3-cf.30" re-checked the installer hash, ran on close and set skipThrough cf.31. The relaunched app loaded cf.30 with settings intact: 7 scenes, profile, 5 audio devices, websocket :42069, Studio reconnected. **`backups\` was created but stayed empty** (see below). Clean exit, 0 memory leaks. |
| 6 promote | ASK OWNER | nothing promoted; cf.25 must never be promoted |

Problems found:
- **Backup before update/rollback is always discarded on this PC.** The installer's backup copy fails to create folders under `plugin_config\obs-browser\…\Service Worker\CacheStorage\…`. Those destination paths are 261 characters, over Windows' 260-character MAX_PATH, because of the `backups\<stamp>-before-<v>\` prefix. `BackupSettings` then marks the copy incomplete and deletes it. The install continues, but with no backup. The folder is also large: `plugin_config\obs-browser` is 583 MB of CEF data. Suggested fix: exclude CEF cache folders (`Cache`, `Code Cache`, `GPUCache`, `Service Worker`, `*ShaderCache`, `DawnGraphiteCache`) from the backup, and/or copy with long-path support. Extend `installer-test.ps1` with a deep path.
- **No restart after a silent update or rollback.** The updater runs the installer with `/VERYSILENT`, and the `.iss` `[Run]` entry is `skipifsilent`, so nothing relaunches the app. Suggested fix: the updater passes a flag, and the installer starts the app (`nowait`) at `ssDone` when that flag is set.
- Observation: the window title shows the upstream version `33.0.3`, not `33.0.3-cf.30`. The cf version shows in the updates dialog and the log.
- Observation: the installer doesn't copy `scripts\`. The copied scene collection still loads `bgm-crossfader.lua` from `%APPDATA%\obs-studio\scripts` (read only), so it would break if stock OBS's folder were removed.

## Task 11 Step 5 re-run (R29), 2026-12-11

Owner-PC re-test of the ruling R29 fixes, again while the owner was away. Start: beta cf.30 installed per user, Beta channel, `backups\` empty, Electron Studio 0.2.31 running (7 processes). The GUI was driven as in the first run (Tools → CertiFried updates…, File → Exit; the app started through WMI `Win32_Process.Create`). No streaming, recording, replay buffer or virtual camera. Stock OBS was not started. Nothing was promoted. Built for this test: beta `v33.0.3-cf.41` (docs-only commit 857c0552f, run 48796875729, 3 assets; the duplicate push run was cancelled).

| check | result | evidence |
|-------|--------|----------|
| cf.30 → cf.40 offered, downloaded, verified | PASS | "Update 33.0.3-cf.40 is ready and installs when you close the app." Pending installer sha256 `fad2c2db…64c7` = release digest. |
| cf.40 installs on quit (old cf.30 updater: no restart expected) | PASS | DisplayVersion 33.0.3-cf.40 about 20 s after Exit. Not restarted, as expected (cf.30 passes no `/RELAUNCH`). Started by hand: title `CertiFried Studio 33.0.3-cf.40 - Profile: Default - Scenes: Default`. |
| backup before cf.40 | PASS | `backups\2026-12-11_055322-before-33.0.3-cf.40`: 699 files, 27.7 MB, longest path 233. No `Cache`/`Code Cache`/`GPUCache`/`CacheStorage` dirs anywhere (both `Service Worker` dirs hold only `Database`). Cookies kept. `Default.json` in it is identical to the live one. Setup log (`%TEMP%\Setup Log 2026-12-11 #003.txt`, since the cf.30 updater passes no `/LOG`): two robocopy passes, exit code 1 each, `Installation process succeeded.`, `CertiFried: setup finished: installed 33.0.3-cf.40`, `Log closed.` |
| rollback floor on cf.40 | PASS | Only cf.30/cf.31/cf.40 installers kept; the dialog shows a disabled "Can't roll back below 33.0.3-cf.37". |
| cf.40 → cf.41 with the app open | PASS | "Update 33.0.3-cf.41 is ready. It installs when you close the app, and the app restarts." sha256 `1602daf3…8445` = release digest. |
| automatic restart after the update | PASS | Exit 06:19:46. Setup ran `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /RELAUNCH=1 /LOG=…\updates\last-install.log`. App running again 06:20:05 with the title `CertiFried Studio 33.0.3-cf.41 - …` (about 20 s). The log shows `setup finished: installed 33.0.3-cf.41` (06:20:05.653), then `Restarted …\certifried-studio.exe` (06:20:05.686), then `Log closed.`. The bridge logged `Updated to 33.0.3-cf.41.` and the pending folder was emptied. |
| restarted app not elevated | PASS | Method: a C# `Add-Type` helper, `OpenProcessToken(TOKEN_QUERY)` + `GetTokenInformation(TokenElevation, TokenElevationType, TokenIntegrityLevel)`, run from a non-admin shell; owner via WMI `GetOwner`. cf.41 PID 555788: `TokenIsElevated=0`, `ElevationType=Limited(3)`, `Integrity=Medium(0x2000)`, owner `DEATH-PC\crawf`, parent = the Setup `.tmp` process. |
| backup before cf.41 | PASS | `backups\2026-12-11_061950-before-33.0.3-cf.41`: 703 files, 31.8 MB, no cache dirs. |
| rollback cf.41 → cf.40 | PASS | "Roll back to 33.0.3-cf.40" → confirm → "Rollback to 33.0.3-cf.40 runs when you close the app, and the app restarts." Exit 06:21:34. Setup was `updates\installed\33.0.3-cf.40.exe` with `/RELAUNCH=1`. App running again 06:21:54 on cf.40 (about 20 s): not elevated (`Limited(3)`, Medium, owner crawf). The bridge logged `Rolled back to 33.0.3-cf.40.` and skipThrough became cf.41. |
| backup before the rollback | PASS | `backups\2026-12-11_062136-before-33.0.3-cf.40`: 701 files, 27.9 MB, no cache dirs. Log: `setup finished: installed 33.0.3-cf.40`, then `Restarted …`. |
| settings intact | PASS | Before and after every step: profile Default, collection `Default.json` (same sha256 `D17BAF2D9FED…`), 7 scenes, 64 other sources (71 in total), current scene IN-GAME. |
| stock OBS untouched | PASS | `%APPDATA%\obs-studio`: 8507 files, 593,824,702 bytes, `basic\scenes\*.json` combined hash `5A525633…156E`, identical at start, after cf.40, after the rollback and at the end. obs64 never ran. |
| end state | PASS | cf.40 installed, Beta channel, closed with File → Exit (log: `Number of memory leaks: 0`). Electron Studio still running with the same 7 PIDs. |

Notes:
- skipThrough is now cf.41 because of the rollback, so cf.41 (docs only) is not offered again; the next beta will be.
- The cf.30 → cf.40 step used cf.30's old updater, so that Setup log went to `%TEMP%` (no `/LOG`) and there was no restart, as expected. Both later steps used the new updater.
- Evidence (screenshots, Setup logs, timelines, scripts) is kept locally, not in the repo, under `.superpowers/sdd/2026-12-10-certifried-studio-app-stage1/task11-r29-rerun-evidence/`.

## Task 2.13 stage 2 acceptance, 2026-12-12

Run on the owner's PC while the owner was away, with beta `v33.0.3-cf.81` (Studio 0.2.32 inside). The owner was not live: there was no OBS or app process, and Electron Studio's log said OBS was unreachable. No stream, recording, replay buffer or virtual camera was started. Electron Studio 0.2.32 was quit from its tray, and afterwards started again through WMI and hidden to the tray (connected, deviceId 2). Nothing was promoted.

| check | result | evidence |
|-------|--------|----------|
| update cf.40 → cf.81 with the app's updater | PASS | Pending Setup sha256 `3faf6b92…89e4a` = release digest. Installed on Exit and restarted by itself in about 29 s. Backup `…-before-33.0.3-cf.81` made. |
| Studio dock appears and loads | PASS | `first start with the Studio dock: shown as a window over the main window`, then the engine is ready and the dock shows its page. |
| import of Electron Studio's settings | PASS | `studio\.electron-import.json` `state: done`, `attempts: 1`, nothing failed. Settings, 2 secrets, dashboard sounds and voice files came over. 123 voice commands. |
| pairing: same device, connected | PASS | Device `{id: 2, name: Death-PC}`, the same as Electron Studio's. `CertiFried connection connected deviceId 2`. |
| secrets decrypt | PASS | `obsPassword`, `deviceToken` and `dockUrls` all decrypt with DPAPI (checked by hash, never printed). |
| `%APPDATA%\CertiFried Studio` byte-identical | PASS | The manifest of 81 files (path, size, mtime, SHA-256) after the tray quit, after the import and at the end is identical. |
| `*-before-studio-import` backup | PASS | `backups\2026-12-12_113023-before-studio-import` (860 files, 34.9 MB). |
| docks use the owner's existing dock key | PASS | The one key in `user.ini` (hash prefix `903AE9FE…`) is the only key in Studio's `dockUrls` secret. `kept the dock key … {"docks":3}`. No new key was made. |
| every Studio tab opens in the dock (14) | PASS | Screenshot of each tab. |
| real OBS mic tap delivers frames | PASS | `CF_SMOKE=1` run: bridge mic frames 811 → 981 in 5 s, `mic.state on`. Engine `state.smoke.pcmFrames` 1384, `voice.mic on`. |
| voice through `CF_STUDIO_VOICE_FILE` (R5), 14 phrases | PASS | "what can I say" and "list the commands": `pc.help`. Small talk: not sure enough, nothing ran. "Switch to the full camera": scene switched, then switched back to IN-GAME. "Switch to CertiFried Studio": `app.focus`. Mic up/down: ran (see Voicemeeter). |
| Studio sound plays to the chosen device | PASS | Play "Alert sound (Streamlabs)" to Windows default: `sound.started` and `sound.ended`, decoded 1. |
| sound device-unplug fallback | SKIPPED (owner) | Needs a cable pulled. |
| Voicemeeter volume command, restored | FAIL (Studio bug), restored | Strip[0] 2 → 5 (+3) → **−1** (−3 read a stale 2). Set back to 2.0 dB through the Remote API and read back 2. |
| lights `test` | PASS | "Govee H6054 (0941): flashed." |
| heart rate panel | PASS (panel) | Bluetooth scan works. The owner's watch was not broadcasting (the same in Electron Studio). |
| hotkeys registered | PASS | Test hotkey F22 = Stop all sounds fired (Activity "Hotkey F22"), fired again after the engine restart, then removed. |
| "close CertiFried Studio" refused | PASS | "quit CertiFried Studio" + "Confirm" gave `app.close refused: protected`. "close the CertiFried Studio window" + "Confirm" gave `window.close refused: protected`. The app kept running. |
| engine crash recovery | PASS | Stopped only the app's `studio-engine\node.exe` (parent = certifried-studio). It restarted in 1.3 s and was ready in 1.7 s. The dock reconnected and showed CertiFried and OBS connected. |
| measurement `stage2-idle` (Studio dock and 3 CertiFried docks open, Electron Studio closed) | PASS | 1199.8 s, 0% skipped frames, 1.249 ms average render (baseline 1.569). Total average private memory **4575.8 MB vs baseline 5734.8 MB** (−1159 MB, −20.2%). `compare --require-ram-below`: PASS. |
| `%APPDATA%\obs-studio` untouched | PASS | 8507 files, 593,824,702 bytes, scenes hash `5A525633…156E` at the start and at the end. |

Problems found:
- **Voicemeeter `adjust` reads a stale gain** (Studio `voicemeeter.js` `gain()`): a −3 dB adjust 6.5 s after a +3 dB adjust on the same strip started from the value before the +3, so the mic gain drifts. Needs a Studio fix (poll `IsParametersDirty` until clean before the read, or remember the last value written).
- **From the second start the CertiFried chat, activity and controls docks are hidden.** The custom docks are taken out of `user.ini` (Task 2.7), but the built-in ones stay unchecked in Docks. When turned on, they open as small floating windows on the primary monitor. Their visibility and place should carry over.

Notes:
- `measure.mjs` has no `--duration`/`--require-ram-below` on `run`. It was run as `run --label stage2-idle --minutes 20 --password-from-obs-config %APPDATA%\certifried-studio-app`, then `compare <baseline> <result> --require-ram-below`.
- Evidence (screenshots, manifests, voice WAVs, polls, scripts) is kept locally under `.superpowers/sdd/2026-12-11-certifried-studio-app-stages2-5/task-2.13-evidence/`.
| 2026-12-13 | stage3-idle | 1193.1 | 0 | 0 | n/a | 1.162 | 4646.5 | 2026-12-13-stage3-idle.json |

## Task 3.5 stage 3 acceptance, 2026-12-13

Run on the owner's PC while the owner was not live: no OBS, app or other streaming program was running, and Electron Studio's log said OBS was unreachable. Electron Studio was quit from its tray (it installed its already-downloaded 0.2.33 update on that quit, its normal path), and afterwards started again through WMI and hidden to the tray (connected, deviceId 2). Every guard fix, the optional-source mark and the scratch recordings ran on a scratch profile and a scratch scene collection, which were removed afterwards. No stream, replay buffer or virtual camera was started. Nothing was promoted.

| check | result | evidence |
|-------|--------|----------|
| stage 3 beta published | PASS | Run 49101871332 (fab5e4299, publish): `v33.0.3-cf.100`, Setup sha256 `3419b9ee…c50f9a`. Fix beta `v33.0.3-cf.101` (run 49105535239, a05f8b4dd), Setup sha256 `08a4422b…b7ca32`. Docs-only update-test beta `v33.0.3-cf.102` (run 49108780547, e1fe85c9f), Setup sha256 `2d8ae703…0e4d`. All runs green, ctest 32/32 then 33/33, smoke PASS. |
| update cf.86 → cf.100 with the app's updater | FAIL (bug), fixed in cf.101 | Setup waited 60 s for the app and stopped with nothing changed (Task 2.15 wait worked as designed). The app itself could not exit: obs-websocket's unload took 61 s (03:37:47 → 03:38:48) and finished 20 ms after Setup gave up. Cause: `QProcess::startDetached` gives Setup every inheritable handle of the app (Qt 6.11 passes `bInheritHandles=TRUE`), including obs-websocket's asio sockets. cf.100 was then installed by hand after the app had exited. |
| update cf.101 → cf.102 with the app's updater | PASS | `last-install.log`: waiting for 1 process, `the app's processes exited; waited 0.5 s`, backup `2026-12-13_045213-before-33.0.3-cf.102`, `Installation process succeeded`, `Restarted`. The app was back as cf.102 in 28 s. obs-websocket unloaded at once (04:52:12.630). |
| Performance dock facts (RTX 5080) | PASS | `facts gpu="NVIDIA GeForce RTX 5080" vendor=nvidia vramMB=15977 … encoders=nvenc_h264,nvenc_hevc,nvenc_av1,amf_h264,amf_hevc,x264 tested=5/5`. Dock: "Quality tier 4 of 4: 1920x1080 at 60 fps, 6000 kbps, stream encoder NVIDIA NVENC H.264" (R34: H.264 even with AV1 present). |
| temperature from NVML | PASS | Dock and stats line 33-35 °C; `nvidia-smi` read 30 °C the same hour. |
| Windows checks match the PC | PASS | HAGS on (HwSchMode 2) = attention; Game Mode on (default); Game DVR background recording off (HistoricalCaptureEnabled 0); power plan Ultimate Performance; C: 372.9 GB free; driver 621.47. |
| encoder test-create | as expected | `tested=5/5`. Creating an encoder in libobs opens no hardware session, so this proves only that the five encoder types register (Task 3.2 minor). |
| fix button end to end (`browser_fps_cap`) | PASS | Apply: 4 scratch browser sources `fps_custom true, fps 30, shutdown true`; Undo: back to `fps_custom false, shutdown false`. Log `applied by the person` / `undone by the person`. |
| not-live fix end to end (`switch_encoder`) | PASS | During a scratch recording with x264 placebo on a noise page: notice `encode_overload`, the dock red, and switch_encoder / lower_output_res / lower_fps "Available after you stop" with Apply disabled (a click changed nothing). Right after the stop: Apply x264 → NVIDIA NVENC H.264, profile journal written; Undo restored x264 and cleared the journal. |
| collection-load revert | PASS | Cap applied, app exited: the collection kept the journal; next start: `undid the fixes saved with this scene collection: 0 item(s) shown, 4 browser source(s) restored`. A collection switch also saved the originals. |
| "Optional when the PC is struggling" | PASS (mark only) | The entry is in the source menu, checks, logs `a source was marked as optional` and saves `cf_optional: true`. `hide_optional_sources` itself was not offered: it needs render lag, GPU saturation or VRAM pressure, none of which occurred. |
| Restart elevated / GPU priority explanation | not shown (as designed) | `graphics priority: failed; running elevated: no`, but no render lag was seen, so the section does not appear (R38 rule needs both). Accept/decline stays owner-only (R40). |
| plugins view | PASS | `third-party plugins: 0`; the dialog lists none of the app's own modules. |
| diagnostics zip has no secrets | PASS | 10 files. The websocket password, the stream key, Studio's OBS password, device token and dock key were searched literally, base64, URL-encoded and JSON-escaped: 0 matches each (positive control "RTX 5080": 11). The profile path appears only as `%USERPROFILE%`. |
| measurement `stage3-idle` (Studio dock and 3 CertiFried docks open, Electron Studio closed) | PASS | 1193.1 s, 0% skipped frames, 1.162 ms average render (baseline 1.569). Total average private memory **4646.5 MB vs baseline 5734.8 MB** (−1088.3 MB, −19.0%; +70.7 MB vs stage2-idle). `compare --require-ram-below`: PASS. |
| owner's profile and collection unchanged | PASS | SHA-256 of every file in `basic\profiles\Default` and `basic\scenes` identical before and after. |
| `%APPDATA%\obs-studio` and `%APPDATA%\CertiFried Studio` untouched | PASS | 8507 files, 593,824,702 bytes, scenes hash `5A525633…156E`; Electron manifest identical (81 files) from its quit to its restart. |

Problems found:
- **Updater installs never finished from the app (fixed in cf.101).** See above. Updates started by cf.100 or older still stop safely after 60 s each time the app is closed with an update pending; install cf.101 or later by hand once.
- **Every cf.100+ exit reports bmalloc leaks** (`Number of memory leaks: 3` to `5`; cf.86 had 0). Probably the performance guard's pinned module or its watchers keep libobs allocations past shutdown.
- **A misleading warning at every start:** `the frontend has no certifried_frontend_busy proc` is logged because the dock asks before rule G01 registers the proc (post_load runs before `InitPrimitives`). Later calls find it (switch_encoder worked), so only the log line is wrong.
- **Creating a profile while a 2560x1440 collection is loaded rescales it** (OBS 31+ keeps relative positions and rewrites the absolute ones for the new canvas, then saves them on the collection switch). It came back exactly when the owner's profile loaded again; the `.bak` copy was put back from the original. Test procedures should switch to the scratch collection first.

## Task 4.4 stage 4 acceptance (portable beta, first-run wizard), 2026-12-13

Run on the owner's PC while the owner was not live: no OBS or app process was running, and Electron Studio's log said OBS was unreachable (`ECONNREFUSED 127.0.0.1:42069` every 30 s). Electron Studio 0.2.33 was quit from its tray (no update was pending, so none ran), and started again afterwards through WMI with its usual command line and hidden to the tray (connected, deviceId 2, voice listening). No stream, recording, replay buffer or virtual camera was started. No UAC prompt could appear: an accept-all run never offers the elevated plugin copy (`findPlugins`: `canElevate = !acceptAll || smokeElevate`, and `CF_SMOKE_PLUGIN_UNELEVATED` was not set), and in portable mode the plugin folder is `<portable>\plugins`, which is writable. The installed app (cf.102) was not run or changed. Nothing was promoted.

Build: beta `v33.0.3-cf.113` (commit 8c00a56f3; the later Task 4.3 fix round touches only the installer). Portable zip sha256 `ec25105b…c6e5d5` = `SHA256SUMS.txt` = release digest. Unzipped into `%TEMP%\cf-portable-test` (3722 files, `portable_mode.txt`) and started through WMI (`cmd /c` with `CF_SMOKE_WIZARD=accept-all` set for that process only).

| check | result | evidence |
|-------|--------|----------|
| portable mode | PASS | `Portable mode: true`; window `CertiFried Studio 33.0.3-cf.113 - Portable Mode - …`; `Studio data: %TEMP%\cf-portable-test\config\certifried-studio-app\studio`; `certifried-studio links: not registered by a portable copy`. |
| wizard, accept-all | PASS | `the wizard opened (first run; OBS Studio settings found, 1 plugin(s) offered, plugin folder writable or not needed)`, `Studio import state 'done', 5 item(s) brought over`, `backup 2026-12-13_132118-before-first-run made`, `1 plugin(s) copied, 0 already there, 0 failed`, `plan saved (copy yes, apply tier yes, hybrid MP4 yes); restarting`, at the close `the plan was applied (OBS Studio settings copied)`. |
| restart after Finish | FAIL (crash) | The first process crashed while unloading obs-browser at its close (CEF CHECK on `CrBrowserMain`, `Unhandled exception: 80000003`; WER: Qt6Core.dll c0000005), **after** the plan was applied, so no restart happened. Started again by hand: `the browser dock profile was copied`, the 6 summary lines, `first run: done`. Two later starts (one closed 3 s after the Studio engine was ready) exited cleanly, so it did not reproduce. Root cause found and fixed in Task 4.4a (below). |
| imports land in the portable `config\` | PASS | Compared with `%APPDATA%\obs-studio` file by file: `basic\profiles` 6 identical + `Default\basic.ini` and `streamEncoder.json` changed by the tier and hybrid MP4 (`RecFormat2=hybrid_mp4`); `basic\scenes` `Default.json` (71 sources, 7 scenes, current IN-GAME; the Lua script path now points at the portable `config\…\scripts`) and its `.bak` rewritten, the other 2 files identical; `scripts\` 1/1, `global.ini`, obs-websocket 1/1, rtmp-services 4/4, win-capture 3/3 identical; obs-browser profile 644 identical, 136 rewritten by the restarted browser, caches not copied (by design). Logs, profiler data, `updates\` and `themes\` are not on the import list. The Studio import marker says `state done, attempts 1, failed 0, settingsImported true`; the engine connected to the portable app's obs-websocket (OBS 33.0.3) and to CertiFried as deviceId 2, voice listening (123 phrases). The plugin went to `%TEMP%\cf-portable-test\plugins\logi_obs_plugin_x64` and loaded. |
| `%APPDATA%\obs-studio` byte-identical | PASS | Relative path + size + SHA-256 of every file: 8507 files, 593,824,702 bytes, manifest `228A1C9E…`, the same before and after both app runs. Stock OBS was not running at any time, so nothing is excluded. |
| `%APPDATA%\CertiFried Studio` byte-identical | PASS | Manifest after the tray Quit vs before the restart: 81 files, 1,446,952,459 bytes, `58F67C37…`, identical. The repro round (Electron quit again): 81 files, `1F36DF70…`, identical too. |
| `%APPDATA%\certifried-studio-app` (installed app) untouched | PASS | 13566 files, `039A8BE8…`, identical before and after. |
| close and clean-up | PASS | Closed by WM_CLOSE to the main window (exits in 2 s, `Number of memory leaks: 3`, the known cf.100+ count). No process left from the folder; `%TEMP%\cf-portable-test` and the download folder deleted. |

Problems found:
- **The first process crashed at its close after the wizard's Finish, so the app did not restart by itself.** The settings were already applied; opening the app again finished the first run. CEF's own shutdown check failed while obs-browser unloaded, about 8 s after the start. CI's wizard step (same flow, fake OBS folder, no dock key) restarted cleanly, and a plain close at the same timing did not crash. Windows kept two full process dumps in `%LOCALAPPDATA%\CrashDumps` (left there for the owner/controller: they may hold secrets from process memory). **Task 4.4a:** symbolized with the official obs-browser PDBs (stack frames only), both dumps show CEF's thread running obs-browser's `QCefWidgetInternal::Init` task (`CefBrowserHost::CreateBrowserSync`) for a browser dock the close had already deleted, while the main thread waited for CEF in obs-browser's unload; CEF's check failed (80000003), and the Qt6Core c0000005 was that dock's `OnBeforeClose` signal sent to freed memory. The Studio dock opened its page 0.3 s after the restart was asked for, while CEF's thread was still busy. A local run of the same close (CEF's thread kept busy, a dock opened right before the restart) crashed the same way 3 times out of 3 without the fix and closed cleanly 4 times out of 4 with it. Fixed: the restart and the close wait until CEF has run every queued making of a dock's browser (PATCHES.md, "The restart and browser docks"); CI's wizard step now closes the app while a test dock is being made and loading.
- **Portable copies don't see their own third-party plugins as third-party.** The performance guard logs `third-party plugins: 0` while `logi_obs_plugin_x64` is loaded from `<portable>\plugins`, because `<portable>` is the app folder and the plugin folder sits inside it. **Fixed in Task 4.4a:** only the modules the package ships count as the app's own; the local check logged `third-party plugins: 1, 0 named in recent crash reports: logi_obs_plugin_x64.dll`.
- **The tier lowers a larger canvas.** The owner's profile had a 2560x1440 canvas with 1920x1080 output; the tier (4 of 4 on the RTX 5080) set the canvas to 1920x1080 as well, so OBS rescaled the copied collection's items. The page asks first (spec 6.6), but a tier-4 PC losing its 1440p canvas may be unwanted. **Changed in Task 4.4a (controller ruling):** an imported profile keeps its canvas and Apply sets only the output (1920x1080 here), frame rate, encoder and bitrate; shrinking the canvas is a separate checkbox, off by default. The local check on a copy of this profile kept 2560x1440 and set the output to 1920x1080.
