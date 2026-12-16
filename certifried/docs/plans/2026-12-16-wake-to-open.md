# "Computer, open the Studio" Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Saying "<lead word>, open the Studio" opens the CertiFried Studio App from closed (wake listener), from the tray (new close-to-tray option + in-app command) or from behind other windows.

**Architecture:** Three parts. (1) An engine PC command `studio.show` in CertiFriedUtility `desktop/studio` (ships as Electron Studio 0.2.35, re-pinned into the app). (2) In the app: OBS source rules (rebrand rules `T01`–`T06`) add a "close to tray" option; the bridge writes `wake.json` (lead word + Windows mic endpoint) and owns the "Open the Studio by voice when it's closed" switch (an HKCU Run value). (3) `certifried-wake.exe`, a small Win32 program on sherpa-onnx keyword spotting, built by this repo's CMake, packaged and installed with the app.

**Tech Stack:** Node 22 (engine, `node --test`), C++20 + Qt 6 + OBS 33.0.3 frontend (bridge, rules), Win32/WASAPI + sherpa-onnx C API (listener), Inno Setup 6, GitHub Actions `certifried-build.yaml`.

**Spec:** `certifried/docs/specs/2026-12-16-wake-to-open-design.md` (owner-approved 2026-12-16). Read it first.

## Global Constraints

- Owner rules: no telemetry; no cost-incurring changes; repos are public (never commit secrets); never test while live; nothing permanent changed during testing; never write `%APPDATA%\obs-studio` or `%APPDATA%\CertiFried Studio` from tests or by hand; 127.0.0.1 never localhost; never bypass UAC; never force-kill the owner's Studio; never touch Notepad windows.
- Both apps are maintained forever: never call either "old/older" or "new" in any string, comment or doc.
- Never edit the server production tree by hand: engine work in a server worktree, landed with `scripts/deploy.sh land` (lock `/home/death/cf-deploy/agent-ship.lock`).
- CI etiquette: local checks first (`node --test "certifried/**/*.test.mjs"`, engine `npm test`), at most one CI run per fix.
- Lead word default `"computer"`. Phrases (after the lead word): `open the studio`, `open studio`, `start the studio`, `launch the studio`; in-app also `show the studio`.
- Mutexes: `Local\CertiFriedStudio-App`, `Local\CertiFriedStudio-Electron` (exist), `Local\CertiFriedStudio-Wake` (new). Listener window class `CertiFriedWake` (new, for a polite quit: `WM_CLOSE`).
- Files: `%LOCALAPPDATA%\CertiFried Studio App\wake.json` (written by the app, read by the listener), `%LOCALAPPDATA%\CertiFried Studio App\logs\wake.log` (listener; never audio, never words except "heard the open phrase").
- Run value: `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`, name `CertiFried Studio wake`, data `"<app>\bin\64bit\wake\certifried-wake.exe"` (its own folder since ruling R17; first written as `bin\64bit\certifried-wake.exe` in this plan). Present = switch on. Off by default.
- Close-to-tray config: user config `BasicWindow` / `CfCloseToTray` (bool, default false).
- Listener timings: mutex poll 2 s; cooldown after a hit 15 s; launch watch 30 s.
- Pass mark (spec): ≥90% of 3+ TTS voices × 5 takes (clean and with game audio) caught; zero fires on the near-miss list and on 1 h of game/stream audio; zero false opens in one evening's `--dry-run` trial on the owner's PC.
- Copy, exact: tray tooltip `Listening for '<lead>, open the Studio'` (+ ` — mic: <name>` and, after a fallback, ` (using "computer")`); tray menu `Open the Studio now`, `Stop listening until next sign-in`, `Turn off`; failure notice `Couldn't open CertiFried Studio`; Tools item `Open the Studio by voice when it's closed`; settings checkbox `Closing the window keeps CertiFried Studio running in the tray`.

## Plan rulings (made while planning; tell the owner in the hand-off)

- **P1 — `studio.show` follows the normal live pause.** The spec said it would not pause while live. Hiding to the tray is refused while streaming, recording or with the virtual camera on (spec B), so while live the Studio is never in the tray. The live pause also drops everything in the PC pipeline at once (`pc-voice.js` `sample()`), so carving out one command costs real risk for no gain.
- **P2 — Lead word is turned into keywords by the listener's own BPE encoder.** sherpa-onnx keyword spotting needs keywords already split into the model's word pieces. Its runtime BPE encoding exists for hotwords only. The listener ports sentencepiece-BPE encoding (repeatedly merge the adjacent pair whose merged piece scores highest in `bpe.vocab`) and is tested against pairs produced by sherpa-onnx's own `text2token`.
- **P3 — The Run value is the switch.** No second copy of the setting exists. The Tools checkbox and the tray's `Turn off` both read and write that one value.
- **P4 — sherpa-onnx comes straight from its GitHub releases, pinned by sha256** (`certifried/wake/sherpa-pin.json`). There is no mirror release: the source is a normal versioned release, unlike the whisper files, which come out of a Studio exe.
- **P5 — The bridge reads the lead word read-only from `<engine userData>\settings.json`** (`voice.pc.leadWord`) whenever it writes `wake.json`. No engine host method is added for this.

## Review Focus

- The voice mic is unplugged or its endpoint disappears (Voicemeeter restarting) while the listener runs. Expected: it falls back to the default device, retries with backoff, and never spins or crashes (Task 5 test `capture_lost_falls_back`).
- The app is launched but dies before its mutex appears. Expected: one `Couldn't open CertiFried Studio` notice after 30 s, then listening resumes (Task 4 test `launch_watch_times_out_once`).
- The lead word can't be encoded (accents, emoji, non-Latin, empty, 40 characters). Expected: fall back to `computer` and the tooltip says so (Task 4 test `unencodable_lead_falls_back`).
- Windows sign-out or shutdown while close-to-tray is on and the window is visible. Expected: OBS quits normally, nothing is hidden, and sign-out is not blocked (Task 2 rule test `session_end_never_hides`).
- The tray icon is unavailable or turned off by hand-editing the config while close-to-tray is on. Expected: closing quits as before; it is never hidden with no way back (Task 2 rule test `no_tray_never_hides`).

---

### Task 1: Engine — `studio.show` PC command (CertiFriedUtility `desktop/studio`, Electron Studio 0.2.35)

Work in a server worktree `/home/death/scratch/wake-show` (branch `wake-show` from `origin/main`) with a PC sparse clone `C:\Users\crawf\Documents\CertiFried\wake-show` (desktop + docs), as done for voice-pc-control (memory `project_certifried_voice_pc_control.md`).

**Files:**
- Modify: `desktop/studio/src/main/pc-commands.json` (new action after `pc.help`)
- Modify: `desktop/studio/src/main/pc-run.js` (`createPcRun` option `onShowStudio`, action `studio.show`, header comment table)
- Modify: `desktop/studio/src/main/pc-labels.js` (`'studio.show': 'show CertiFried Studio'`)
- Modify: `desktop/studio/src/main/main.js` (~line 885: pass `onShowStudio: () => showWindow()`)
- Test: `desktop/studio/test/pc-run.test.js`, `desktop/studio/test/pc-match.test.js`, `desktop/studio/test/pc-labels.test.js`

**Interfaces:**
- Produces: action id `studio.show` (safety `safe`, no targets); `createPcRun({ …, onShowStudio })`. A missing `onShowStudio`, or one that throws, gives `{ ok: false, code: 'failed' }`.

- [ ] **Step 1: Write failing tests**
  - pc-match: after the lead word, `open the studio`, `open studio`, `show the studio`, `start the studio`, `launch the studio` each match `studio.show` and never `app.open`. `open studio one` still matches `app.open` when a Start-menu app called "Studio One" is in the lists. Add `'studio.show'` to the action list at `test/pc-match.test.js:48`.
  - pc-run: in the action table at ~line 190, add `'studio.show': [{}, (x) => assert.equal(x.shows, 1)]`. Add `test('studio.show: a missing or failing onShowStudio is failed')`.
  - pc-labels: `label('studio.show') === 'show CertiFried Studio'`.
- [ ] **Step 2:** Run `npm test` in `desktop/studio`. Expected: the new tests fail.
- [ ] **Step 3: Implement.** Add the pc-commands.json entry `{ "id": "studio.show", "safety": "safe", "say": "open the Studio", "patterns": ["open the studio", "open studio", "show the studio", "start the studio", "launch the studio"] }`. Add the runner action, mirroring `pc.help`. In main.js, wire it to the existing `showWindow()`; in the app this reaches the bridge's `window.show` through `electron-shim.js` `show()`. If the matcher's tie rule lets `app.open {app}` win, fix it in `pc-match.js` so a whole-pattern match on a fixed action beats a `{app}` slot. Comment that rule.
- [ ] **Step 4:** Run `npm test`. Expected: all pass, 0 fail. Record the count.
- [ ] **Step 5:** Bump `desktop/studio/package.json` and both root fields of `package-lock.json` to `0.2.35`. Commit `feat(studio): "computer, open the Studio" shows the Studio window (0.2.35)`.
- [ ] **Step 6: Land and publish.** Push, take the lock, `deploy.sh land <sha>`, then build and publish Electron Studio 0.2.35 by `reference_studio_release_build.md` (build tree `studio-build\0.2.35`, publish.sh `OLD=0.2.34 NEW=0.2.35`; check the OLD value after sed). Expected: live `latest.yml` shows 0.2.35, and the Setup HEAD returns 200 with the built size.

### Task 2: App — close to tray (rules T01–T06)

**Files:**
- Modify: `certifried/build/rebrand-rules.json` (rules below)
- Test: `certifried/build/rebrand-t01.test.mjs` (pattern: `rebrand-m03.test.mjs`, which applies the rules to the real upstream files)

Rules (find/replace on OBS 33.0.3, `count: 1` each; exact anchors are the implementer's, from the real files):
- `T01` `frontend/forms/OBSBasicSettings.ui`: a `QCheckBox` named `cfCloseToTray` right after `systemTrayAlways` (~line 628) in the same layout, text `Basic.Settings.General.CfCloseToTray`, plus a tabstop after `systemTrayAlways`.
- `T02` `frontend/settings/OBSBasicSettings.cpp`: `HookWidget(ui->cfCloseToTray, CHECK_CHANGED, GENERAL_CHANGED);` next to line 373.
- `T03` same file, load (~line 1323): `CfCloseToTray` checked state. Disabled while `systemTrayEnabled` is unchecked.
- `T04` same file, save (~line 3174): write `CfCloseToTray`. Checking it also checks and saves `SysTrayEnabled` (the spec's "turns on the tray icon").
- `T05` `frontend/widgets/OBSBasic.cpp` `closeEvent` (line 1569): right after the geometry save, and before `isReadyToClose()`, hide instead of closing when all of these hold: the setting is on; `SysTrayEnabled` is on; `QSystemTrayIcon::isSystemTrayAvailable()`; there is a `trayIcon`; not streaming, recording, replay-buffer or virtual camera active; not ending the session; not restarting. In that case: `event->ignore(); SetShowing(false); return;`. For "not ending the session", add a flag set in `NativeEventFilter_Windows.cpp` at `WM_QUERYENDSESSION`/`WM_ENDSESSION` (`T06` makes the flag). The implementer confirms how the frontend exposes streaming, recording, replay-buffer and virtual-camera state in 33.0.3.
- `T06` `frontend/utility/NativeEventFilter_Windows.cpp`: set `cf_session_ending = true` on `WM_QUERYENDSESSION` and `WM_ENDSESSION`, before the existing handling.
- `L06` `frontend/data/locale/en-US.ini`: `Basic.Settings.General.CfCloseToTray="Closing the window keeps CertiFried Studio running in the tray"`.

- [ ] **Step 1: Verify the assumption first.** On the owner's PC, while not live: start the installed app with `CF_STUDIO_VOICE_FILE` set to a TTS "computer, show the desktop" WAV, hide it with the tray's Hide, and confirm the command fires (engine log). Expected: the action runs while the app is hidden. If it does not, stop and report: spec B depends on it.
- [ ] **Step 2: Write failing tests** in `rebrand-t01.test.mjs`:
  - `t_rules_apply_once`: every T/L06 rule matches exactly once on the upstream text.
  - `close_hides_only_when_safe`: the patched `closeEvent` contains each guard (outputs, session, tray availability, restart) before `SetShowing(false)`.
  - `session_end_never_hides`: the T06 flag is set before both message cases return.
  - `no_tray_never_hides`: the hide branch needs both `SysTrayEnabled` and `isSystemTrayAvailable()`.
  - `ui_checkbox_wired`: the `.ui` names `cfCloseToTray`; load, save and hook all reference it.
- [ ] **Step 3:** `node --test certifried/build/rebrand-t01.test.mjs`. Expected: fail (no rules).
- [ ] **Step 4:** Add the rules. Run `node --test "certifried/**/*.test.mjs"`. Expected: all pass.
- [ ] **Step 5:** Commit `feat: closing the window can keep the Studio in the tray (rules T01-T06, L06)`. Add a T-rules section to `certifried/PATCHES.md`.

### Task 3: Bridge — `wake.json` and the voice switch

**Files:**
- Create: `certifried/plugins/certifried-bridge/src/wake/wake-config.hpp`, `wake-config.cpp` (pure logic, in `certifried-bridge-core`)
- Create: `certifried/plugins/certifried-bridge/src/wake/wake-switch.hpp`, `wake-switch.cpp` (registry and process work, Windows only, not in core)
- Modify: `certifried/plugins/certifried-bridge/src/audio/mic-tap.cpp` (`mic.start` handler ~line 487: after resolving the source, report it)
- Modify: `certifried/plugins/certifried-bridge/src/plugin-main.cpp` (Tools menu item next to `addWebsocketMenu`; write `wake.json` at engine ready and at quit)
- Modify: `certifried/plugins/certifried-bridge/CMakeLists.txt`, `tests/CMakeLists.txt` (add `wake-config` to `_cf_tests`)
- Test: `certifried/plugins/certifried-bridge/tests/wake-config-test.cpp`

**Interfaces:**
- Produces (namespace `cf`):
  - `std::string wakeEndpointFromSource(const std::string &sourceKind, const nlohmann::json &settings);` returns `settings["device_id"]` for `wasapi_input_capture` when it is a non-empty string, else `"default"`.
  - `std::string wakeLeadWord(const nlohmann::json &engineSettings);` returns `voice.pc.leadWord` trimmed, or `"computer"` if it is missing, empty or not a string.
  - `nlohmann::json makeWakeJson(const std::string &leadWord, const std::string &endpointId, const std::string &deviceName);` returns `{ "version": 1, "leadWord", "endpointId", "deviceName" }`.
  - `bool writeWakeJsonAtomic(const std::filesystem::path &file, const nlohmann::json &j);` writes a temp file, then replaces; creates the folder; false on error.
  - `std::wstring wakeRunCommand(const std::filesystem::path &appDir);` returns `L"\"" + appDir/bin/64bit/wake/certifried-wake.exe + L"\""` (ruling R17 moved it into `wake\`).
  - (wake-switch) `bool wakeSwitchOn();`, `bool setWakeSwitch(bool on, const std::filesystem::path &appDir);` (writes or deletes the Run value; on: starts the listener detached and not elevated, as `detached-start.cpp` does; off: posts `WM_CLOSE` to window class `CertiFriedWake`).

- [ ] **Step 1: Write failing tests** (`wake-config-test.cpp`, `check.hpp` style):
  - `endpoint_from_wasapi`: kind `wasapi_input_capture` with `{"device_id":"{0.0.1.00000000}.{abc}"}` gives that id; `{"device_id":"default"}` gives `"default"`; kind `dshow_input` gives `"default"`; missing or non-string gives `"default"`.
  - `lead_word`: `{"voice":{"pc":{"leadWord":"  jarvis "}}}` gives `"jarvis"`; `{}` gives `"computer"`; `{"voice":{"pc":{"leadWord":5}}}` gives `"computer"`.
  - `wake_json_shape`: has keys `version` (1), `leadWord`, `endpointId`, `deviceName`.
  - `atomic_write`: writes into a new folder under `%TEMP%`, reads back equal, and a second write replaces the file.
  - `run_command_quoted`: the path contains a space and the result is quoted.
- [ ] **Step 2:** Configure with `CF_BUILD_TESTS` in CI (C++ is built only in CI). Locally, do a review pass only.
- [ ] **Step 3: Implement** the pure functions. Then wire them:
  - In `mic.start`, once the tap has resolved the OBS source (or the Mic/Aux channel-3 source for `"communications"`), read its kind, settings and device friendly name. Call `writeWakeJsonAtomic` with the lead word read from `<userData>\settings.json` (P5).
  - Write the file again at engine ready and at quit.
  - Add the Tools checkbox `Open the Studio by voice when it's closed`, checked from `wakeSwitchOn()`. Toggling it calls `setWakeSwitch`; on failure, revert the checkbox and show a `QMessageBox::warning`, as the websocket item does.
- [ ] **Step 4:** Commit `feat(bridge): wake.json and the "open the Studio by voice" switch`.

### Task 4: Listener core (pure, tested)

**Files:**
- Create: `certifried/wake/CMakeLists.txt`, `certifried/wake/src/wake-core.hpp`, `wake-core.cpp`
- Create: `certifried/wake/tests/CMakeLists.txt`, `certifried/wake/tests/wake-core-test.cpp`, `certifried/wake/tests/fixtures/bpe-pairs.txt`
- Modify: `certifried/plugins/CMakeLists.txt` or a new rule-free `add_subdirectory(../wake)`; the implementer picks the existing pattern (R07 adds `certifried/plugins`)

**Interfaces (namespace `cfwake`):**
- `struct BpeVocab { static std::optional<BpeVocab> load(const std::filesystem::path &bpeVocab); };`
- `std::optional<std::vector<std::string>> bpeEncode(const BpeVocab &v, const std::string &word);` takes an upper-cased word, adds the `▁` prefix, and merges the highest-scoring pairs. Returns nullopt if any character is not in the vocabulary.
- `struct Keywords { std::string text; std::string leadUsed; bool fellBack; };`
- `Keywords buildKeywords(const BpeVocab &v, const std::string &leadWord, float threshold);` returns one line per phrase `"<tokens> #<threshold> @<lead> open the studio"`. Falls back to `computer` (`fellBack=true`) when the lead can't be encoded, is empty, or is longer than 3 words or 32 characters.
- `struct WakeFile { std::string leadWord = "computer"; std::string endpointId = "default"; std::string deviceName; };`
- `WakeFile parseWakeFile(const std::string &json);` is lenient; a bad file gives the defaults.
- `bool shouldListen(bool appMutex, bool electronMutex);`
- `class WakeState` (time passed in ms):
  - `onHit(now)` returns `Launch` or `Ignore` (15 s cooldown).
  - `onLaunchResult(ok, now)`.
  - `tick(now, appMutexSeen)` returns `None` or `NotifyFailed`; it notifies once if the mutex is not seen 30 s after a launch, or right away if the launch failed.

- [ ] **Step 1: Make the fixtures.** In a throwaway venv in the scratchpad, `pip install sherpa-onnx` at the sherpa-onnx version chosen now and written into `sherpa-pin.json` in Task 6 (pick it here: the latest release at least 2 weeks old). Run `text2token` with the gigaspeech KWS model's `bpe.model` over `COMPUTER OPEN THE STUDIO`, `JARVIS OPEN STUDIO`, `HEY STUDIO START THE STUDIO`, `LAUNCH THE STUDIO`, `NOVA`. Commit the raw→tokens pairs as `fixtures/bpe-pairs.txt`. Ship `bpe.vocab` from the model package beside the model (Task 6).
- [ ] **Step 2: Write failing tests** (`wake-core-test.cpp`):
  - `bpe_matches_text2token`: every fixture pair is encoded exactly.
  - `keywords_four_phrases`: lead `computer` gives 4 lines, each ending `@computer open the studio`, `@computer open studio`, and so on.
  - `unencodable_lead_falls_back`: `"é😀"`, `""`, `"компьютер"` and a 40-character lead each give `leadUsed=="computer"` and `fellBack`.
  - `wake_file_lenient`: `"{"` gives the defaults; a valid file round-trips.
  - `should_listen_truth_table`: true only when both mutexes are absent.
  - `cooldown_15s`: a second hit at +14 999 ms is `Ignore`, and at +15 000 ms is `Launch`.
  - `launch_watch_times_out_once`: a launch without the mutex gives `NotifyFailed` once at +30 000 ms and `None` after that; mutex seen at +5 s gives no notify; `onLaunchResult(false)` gives `NotifyFailed` on the next tick.
- [ ] **Step 3:** Implement. **Step 4:** Built and run by CI ctest (add `certifried/wake/tests` to the ctest dirs in `certifried-build.yaml`). **Step 5:** Commit `feat(wake): listener core (keywords, BPE, state)`.

### Task 5: Listener program `certifried-wake.exe`

**Files:**
- Create: `certifried/wake/src/main.cpp` (Win32 entry point, no console: `WIN32` subsystem; `--file`/`--dry-run` attach to the parent console)
- Create: `certifried/wake/src/capture.hpp/.cpp` (WASAPI shared-mode capture, 16 kHz mono float via `AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY`; endpoint from `wake.json`, otherwise the default capture device)
- Create: `certifried/wake/src/spotter.hpp/.cpp` (sherpa-onnx C API: `SherpaOnnxCreateKeywordSpotter`, keywords via `keywords_buf` from `buildKeywords`, `num_threads=1`, `provider="cpu"`)
- Create: `certifried/wake/src/tray.hpp/.cpp` (`Shell_NotifyIcon`; the menu and copy from Global Constraints; `NIF_INFO` for the failure notice; reuses the app icon resource)
- Create: `certifried/wake/src/wake.rc` (icon, version info `CertiFried Studio wake listener`)
- Test: `certifried/wake/tests/capture-rules-test.cpp` (pure backoff and fallback decisions split out of capture)

**Behaviour:**
- Takes `Local\CertiFriedStudio-Wake`. If it already exists, exit 0 (one listener per session).
- Creates a hidden window of class `CertiFriedWake`; `WM_CLOSE` means quit.
- Every 2 s: `shouldListen` decides whether to open or close the mic and show or hide the tray icon. Re-reads `wake.json` when its write time changes and rebuilds the keywords.
- On a keyword: `WakeState::onHit`. If the answer is `Launch`, `CreateProcess` `<own dir>\certifried-studio.exe` with working dir `<own dir>`, not elevated. In `--dry-run`, print and log instead.
- Logs to `wake.log`, rotated at 1 MB, keeping one old file.
- `--file <wav>`: run the spotter over a 16 kHz mono WAV (or resample), print `hit <seconds> <keyword>` lines and exit 0. It never opens the mic, never launches, and needs no mutex.
- Tray `Turn off`: delete the Run value (same name as Task 3), then quit. `Stop listening until next sign-in`: quit. `Open the Studio now`: same path as a hit.

- [ ] **Step 1: Write the failing test** `capture_lost_falls_back`: a pure `CaptureRules` returns, for an endpoint failure, these retries: same endpoint at 1 s and 2 s, then the default device, then backoff capped at 30 s. It never retries faster than 1 s.
- [ ] **Step 2:** Implement it. Test hook: `--file` exits non-zero on a missing model or WAV with a clear stderr line.
- [ ] **Step 3:** CI builds `certifried-wake.exe` (packaged in Task 6). Commit `feat(wake): certifried-wake.exe`.

### Task 6: Dependencies, packaging, installer, updater

**Files:**
- Create: `certifried/wake/sherpa-pin.json`: `{ version, libUrl, libSha256, modelUrl, modelSha256, modelDir }` for the sherpa-onnx win-x64 shared C-API release and `sherpa-onnx-kws-zipformer-gigaspeech-3.3M-2024-01-01`. Take the latest sherpa-onnx release at least 2 weeks old, and confirm the archive and file names against that release.
- Create: `certifried/build/wake-deps.mjs` (downloads into `out/wake-deps`, checks sha256, unpacks; exit 0, 1 for usage, 2 for failure) and `wake-deps.test.mjs` (pin schema; a sha mismatch is refused, using a local fixture file)
- Modify: `certifried/build/allowed-urls.json` (the two pinned URLs)
- Modify: `.github/workflows/certifried-build.yaml` (run wake-deps before configure; ctest dirs)
- Modify: `certifried/build/package.mjs` (+ test): copy `certifried-wake.exe`, `sherpa-onnx-c-api.dll`, `onnxruntime.dll` into `bin\64bit\wake` (ruling R17; first planned as `bin\64bit`). Copy the model's encoder, decoder, joiner (int8 where shipped), `tokens.txt` and `bpe.vocab` into `bin\64bit\wake\wake-model\`.
- Modify: `certifried/installer/certifried-studio.iss`, `update-guard.iss`:
  - Before files are copied, quit a running listener (`FindWindow('CertiFriedWake')` → `WM_CLOSE`, wait up to 5 s for `Local\CertiFriedStudio-Wake` to go; then end a `certifried-wake.exe` whose image is under `{app}` only).
  - After install, if the Run value exists, start it with `ExecAsOriginalUser`.
  - `[UninstallRun]`/`[Code]`: quit it, then `RegDeleteValue` the Run value.
- Modify: `certifried/tests/installer-test.ps1`. Assert:
  - the exe, the DLLs and `wake-model\` are installed;
  - after a test install with a fake Run value, the listener started (process present), and a reinstall quits and restarts it;
  - uninstall removes the Run value and leaves no `certifried-wake.exe`.

- [ ] Step 1: failing tests (`wake-deps.test.mjs`, `package-lib.test.mjs` file-list case, installer-test assertions). Step 2: implement. Step 3: local `node --test`, then one CI run (`certifried-build.yaml`). Expected: green, with the installer test and the smoke test unchanged. Step 4: commit `feat(wake): package, install and update the listener`.

### Task 7: Re-pin the engine to 0.2.35

**Files:** `certifried/engine/studio-pin.json`, `certifried/engine/whisper-pin.json` (only if `whisper-mirror.mjs` gives different bytes from 0.2.35; otherwise keep the pin and record the check in `origin`).

- [ ] Point `studio-pin.json` at Task 1's landed commit, following the existing pin flow (`certifried/PATCHES.md`, "Engine dependencies"). Run `node --test "certifried/**/*.test.mjs"`; the CI engine-tests step must run the studio test count from Task 1. Commit `chore(engine): pin Studio 0.2.35 (studio.show)`.

### Task 8: Accuracy check and release

**Files:** Create `certifried/tools/wake-check.mjs` (runs `certifried-wake.exe --file` over a manifest and prints the hit rate and false fires; exit 1 if below the pass mark) and `certifried/tools/wake-check.test.mjs` (manifest parsing and scoring on canned `--file` output). The audio corpus lives in the session scratchpad and is never committed.

- [ ] **Step 1:** Make the corpus locally:
  - the phrase with Piper bear and ryan voices and Windows David, 5 takes each, clean and mixed with game audio;
  - the near-miss list: `computer, open Steam`; `computer, open the downloads folder`; `open the studio` (no lead word); `the studio's open`;
  - 1 h of freely licensed game and stream audio, plus TTS chat readouts.
- [ ] **Step 2:** Run `wake-check.mjs` against the CI-built exe. Tune `threshold` (and the keywords score) in `buildKeywords` callers until the pass mark holds; record the chosen values and results in the ledger.
- [ ] **Step 3:** Publish the app beta via `certifried-build.yaml` (standing approval). Install it on the owner's PC while not live, as for earlier betas.
- [ ] **Step 4:** Ask the owner to tick both switches (Tools item, Settings → General). Run the evening `--dry-run` trial: start a second listener instance with `--dry-run`. The single-instance mutex blocks it, so for the trial the switch's listener is quit first and the dry-run one runs in its place. Review `wake.log` the next day. Expected: zero false opens. Then restart the normal listener.
- [ ] **Step 5:** Stop at "ready to promote". Promotion to stable is owner-only.

## Self-review notes

- Spec coverage:
  - Goals → Tasks 1, 2, 4, 5.
  - Mic → Tasks 3 and 5.
  - Lead word → Tasks 3, 4 and P2/P5.
  - Failure notice → Tasks 4 and 5.
  - Install/update/uninstall → Task 6.
  - Pass mark → Task 8.
  - B verification → Task 2, step 1.
  - Live pause → P1 (a deviation the owner is told about).
- Names used across tasks: `wake.json` keys (`leadWord`, `endpointId`, `deviceName`, `version`), the Run value name, window class `CertiFriedWake` and mutex `Local\CertiFriedStudio-Wake` are the same in Tasks 3, 5 and 6.
