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
