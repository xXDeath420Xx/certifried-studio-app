# Measurements

Performance measurement log for CertiFried Studio runs.

| date | label | durationS | renderSkippedPct | outputSkippedPct | recordSkippedPct | avgFrameRenderMs | totalAvgPrivMB | file |
|------|-------|-----------|------------------|------------------|------------------|------------------|----------------|------|
| 2026-12-10 | baseline-stock-obs | 1196.4 | 0 | 0 | 0 | 1.569 | 5734.8 | 2026-12-10-baseline-stock-obs.json |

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
