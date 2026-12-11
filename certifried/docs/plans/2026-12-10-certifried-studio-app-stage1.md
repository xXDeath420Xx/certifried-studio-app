# CertiFried Studio (all-in-one), Stage 1 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A rebranded OBS Studio 33.0.3 ("CertiFried Studio") that installs per-user next to stock OBS, keeps its own settings folder, behaves exactly like official OBS (GPU priority, signed game-capture hook), makes no calls to obsproject.com, and updates itself from GitHub Releases through an automatic upstream-merge pipeline with owner-only promotion.

**Architecture:** The repository is OBS's own history at tag `33.0.3` plus one top-level `certifried/` folder. Upstream files are **never edited in commits**: a build-time transformer (`certifried/build/rebrand.mjs`) applies a list of literal find/replace rules with expected match counts, and fails the build when upstream changes a line it touches. Packaging starts from the **official OBS release zip** (digest-verified) and overlays only the files we build differently (the frontend exe and its data, rtmp-services, our plugin). Everything else, including `libobs-d3d11.dll` with GPU priority (spec 10.1), stays official and unmodified.

**Tech Stack:**
- OBS 33.0.3 (C/C++17, Qt 6, CMake presets `windows-x64`), Visual Studio 2022, CMake ≥ 3.28.
- Node.js 22 for tools and tests (`node --test`, global `WebSocket`, no npm dependencies), and Inno Setup 6 for the installer.
- GitHub Actions (`windows-2025-vs2026`, the same image upstream OBS releases are built on; ruling R17) and GitHub Releases, plus the `gh` CLI.

**Spec:** `certifried/docs/specs/2026-12-08-certifried-studio-app-design.md` (moved there in Task 1 from `docs/superpowers/specs/`). Sections used here: 3, 6.1, 6.2, 6.7, 7 (stage 1), 8, 10.1, 10.3, 10.4, 10.7, 10.8.

## Global Constraints

- Upstream base: OBS release tag `33.0.3` (latest non-prerelease on 2026-12-10). The pipeline follows release tags only, never `master` or prereleases such as `33.1.0-beta1`.
- libobs and the plugin ABI are unchanged; libobs keeps the file name `obs.dll`.
- Product name: `CertiFried Studio`. No OBS name or logo in the product name, icon, window title or installer branding.
- Executable name is `certifried-studio.exe`.
- Config folder name is `certifried-studio-app`, so the config root is `%APPDATA%\certifried-studio-app`. It must never be `%APPDATA%\CertiFried Studio`, which is Electron Studio's folder.
- Install folder: `%LOCALAPPDATA%\Programs\CertiFried Studio App` (Electron Studio uses `%LOCALAPPDATA%\Programs\CertiFried Studio`).
- Start-menu name is `CertiFried Studio (new)` until Electron Studio is retired.
- Third-party plugin folder stays shared: `C:\ProgramData\obs-studio\plugins` (spec 10.4). Do not rebrand that path.
- The scene-collection importer writes imported collections into the app's own `certifried-studio-app/basic/scenes/` (ruling R14: that literal is the importer's write destination); stock OBS collections stay importable through its file picker.
- Version format: `<upstream>-cf.<n>`, for example `33.0.3-cf.4`. `<n>` = `git rev-list --count <upstream-tag>..HEAD`. Git tags are `v<version>`. A beta is a GitHub prerelease, and promotion flips that release to stable with the same artifacts.
- No cost: GitHub-hosted runners on the public repo, GitHub Releases, unsigned installers.
- Nothing leaves the PC: no telemetry, no obsproject.com calls (no update check, What's New, patron list, log or crash upload, or service-list update), and no OAuth integrations. Twitch, YouTube and Restream client IDs are never set.
- Secrets never appear in the repo, in logs, or in measurement output. This covers the obs-websocket password, stream keys and the privacy-guard words.
- Recordings default to hybrid MP4, which is upstream's default. Never change an imported profile's format silently.
- Install is per-user with no admin prompt. The only admin step is optional virtual-camera registration.
- Use the official binaries listed in `certifried/build/official-required.json` unmodified, taken from `OBS-Studio-<tag>-Windows-x64.zip` and verified against the GitHub asset digest. For 33.0.3 the digest is `sha256:18a68c325adbda6f6082d5281021a8d1e35a6432842800618e8690b71925c107` (235,774,237 bytes).

## Review Focus

1. **A tampered, truncated or digest-less update download is never installed.** Expected: it fails closed and the file is deleted. Tests: Task 7, `pickUpdate` returns nothing for an asset without a digest, and `verifyFileSha256` rejects a mismatch.
2. **An upstream release changes a line a rebrand rule touches.** Expected: the build stops with a report naming the file and rule. Nothing ships half-rebranded. Tests: Task 4, count mismatch gives exit code 2 and a report.
3. **The idle app (not streaming) opens any non-loopback network connection.** Expected: none. Tests: Task 9, connection sampling during the smoke run.
4. **Installing, updating or rolling back loses settings or touches stock OBS.** Expected: settings are kept, a dated backup is made, and `%APPDATA%\obs-studio` is byte-identical afterwards. Tests: Task 8, installer test hashes the folder before and after.
5. **OBS is restarted during a measurement session, so its counters reset to 0.** Expected: the summary still counts frames correctly and never goes negative. Tests: Task 2, the counter-reset case in `summarize`.

## Owner gates (stop and ask the owner at these points)

- **G1, Task 1:** download the OBS source (git fetch of tag 33.0.3 plus 3 submodules) and OBS build dependencies (Qt, CEF and obs-deps, fetched by the CMake preset). Task 5 also downloads the official 33.0.3 Windows zip (235,774,237 bytes).
- **G2, Task 10:** create the public GitHub repo `<owner>/certifried-studio-app`, push, and disable upstream OBS workflows in it.
- **G3, Task 3:** the owner plays a 20-minute **recording-only** session (not live) with stock OBS and Electron Studio while the measurement tool runs.
- **G4, Task 11:** install the first beta on the owner's PC.
- **G5, Task 11:** optional virtual-camera registration, which needs admin.

## File structure

```
certifried/
  README.md                  what this is, licences (AGPL-3.0 combined; GPL-2.0+ OBS parts), how to build
  PATCHES.md                 every rebrand rule and CMake override, one line each, with the reason
  BRANDING.md                product strings + the OBS trademark-guidance check (Task 4)
  docs/specs/…, docs/plans/… design + plans (moved from docs/superpowers/)
  build/
    rebrand.mjs              CLI: --apply | --check | --report
    rebrand-lib.mjs          applyRules(), ruleStatus()
    rebrand-rules.json       literal rules with expected counts
    package.mjs              CLI: overlay official zip + our build → out/package
    package-lib.mjs          planOverlay(), hasGpuPriority(), sha256File()
    official-required.json   official files that must exist and stay official
    ours.json                files/globs we supply over the official tree
    scan-urls.mjs            CLI + extractUrls(), findViolations()
    allowed-urls.json        obsproject.com URLs allowed to remain (user-clicked help links only), with reasons
    version.mjs              computeVersion() → "33.0.3-cf.N"
    *.test.mjs               node --test files next to each lib
  tools/measure/
    measure.mjs              CLI: run | compare
    lib/obs-auth.mjs, lib/obs-client.mjs, lib/processes.mjs, lib/summary.mjs, lib/obslog.mjs, lib/compare.mjs
    lib/*.test.mjs
  measurements/README.md     table of runs; <date>-<label>.json per run
  plugins/CMakeLists.txt
  plugins/certifried-bridge/
    CMakeLists.txt
    src/plugin-main.cpp      module load, Tools-menu action, frontend events
    src/updater/version.{hpp,cpp}
    src/updater/releases.{hpp,cpp}
    src/updater/update-store.{hpp,cpp}   pending/installed bookkeeping, rollback target
    src/updater/updater.{hpp,cpp}        Qt Network fetch/download/verify, launch on exit
    src/updater/updates-dialog.{hpp,cpp} channel, check now, roll back
    tests/test-version.cpp, tests/test-releases.cpp, tests/test-update-store.cpp
  branding/                  app.ico, logo PNG/SVGs (from Studio's icon)
  installer/certifried-studio.iss
  tests/installer-test.ps1
  tests/smoke/smoke.mjs, tests/smoke/fixture/…
.github/workflows/certifried-build.yaml, certifried-upstream-watch.yaml, certifried-promote.yaml
```

---

### Task 1: Repository bootstrap (local)

**Files:**
- Create: `certifried/README.md`, `certifried/PATCHES.md` (header + empty table), `certifried/measurements/README.md` (header + empty table)
- Move: `docs/superpowers/specs/*` → `certifried/docs/specs/`, `docs/superpowers/plans/*` → `certifried/docs/plans/`

**Interfaces:** Produces the local repo (folder `certifried-studio-app`) with branch `main` = tag `33.0.3` + our commits; remote `upstream` = `https://github.com/obsproject/obs-studio.git`.

- [ ] **Step 1 (G1):** Ask the owner to approve the source download. Then, in the folder, move `docs/` aside to `..\_cf-docs-tmp`, and run: `git init -b main`, `git remote add upstream https://github.com/obsproject/obs-studio.git`, `git fetch upstream refs/tags/33.0.3:refs/tags/33.0.3`, `git reset --hard 33.0.3`, `git submodule update --init --recursive`.
- [ ] **Step 2: Verify.** `git describe --tags` prints `33.0.3`. `git submodule status` shows 3 entries with no leading `-`: `deps/libdshowcapture/src`, `plugins/obs-browser`, `plugins/obs-websocket`.
- [ ] **Step 3:** Move the docs into `certifried/docs/specs` and `certifried/docs/plans`. Write README.md covering what the app is, its licence (the combined work is AGPL-3.0-or-later; OBS parts are GPL-2.0-or-later; source is this repo), and "build: see `.github/workflows/certifried-build.yaml`".
- [ ] **Step 4: Commit.** `git add certifried && git commit -m "chore: add certifried/ project folder and design docs"`

### Task 2: Measurement tool

**Files:** `certifried/tools/measure/measure.mjs`, `lib/obs-auth.mjs`, `lib/obs-client.mjs`, `lib/processes.mjs`, `lib/summary.mjs`, `lib/obslog.mjs`, `lib/compare.mjs`, tests `lib/*.test.mjs`

**Interfaces (Produces):**
- `obsAuth(password: string, salt: string, challenge: string): string`
- `connectObs({url: string, password: string}): Promise<{request(type: string, data?: object): Promise<object>, close(): void}>`. This is obs-websocket v5 over the global `WebSocket`. It sends Identify with rpcVersion 1, and a request rejects when `requestStatus.result === false`.
- `parseProcessJson(text: string): Array<{name: string, pid: number, wsMB: number, privMB: number, cpuSec: number}>`. The input is PowerShell `Get-Process | Select-Object ProcessName,Id,WorkingSet64,PrivateMemorySize64,CPU | ConvertTo-Json -Compress`.
- `GROUPS`: `{obs: /^(obs64|certifried-studio|obs-browser-page|obs-ffmpeg-mux)$/i, studio: /^CertiFried Studio$/i, whisper: /^whisper-server$/i, studioHelpers: /^(heart-ble-helper|govee-ble-helper)$/i, veyra: /^veyra/i}`
- `summarize(samples: Sample[], cores: number): Summary`
  - `Sample` = `{t: number /*ms*/, stats: GetStatsResponse, record: GetOutputStatusResponse|null /* ruling R11: GetRecordStatus has no frame counters in obs-websocket 5.7.6; use GetOutputStatus on the active adv_file_output/simple_file_output */, procs: ReturnType<parseProcessJson>}`
  - `Summary` = `{durationS, renderSkippedPct, outputSkippedPct, recordSkippedPct, avgFrameRenderMs, p95FrameRenderMs, groups: {[g]: {avgPrivMB, maxPrivMB, avgWsMB, avgCpuPct}}, totalAvgPrivMB}`
- `parseAudioBuffering(logText: string): {events: number, maxTotalMs: number}`. It matches `/adding (\d+) milliseconds of audio buffering, total audio buffering is now (\d+) milliseconds/`, the format confirmed in `libobs/obs-audio.c`.
- `compare(baseline: Summary, candidate: Summary, {requireRamBelow: boolean}): {pass: boolean, reasons: string[]}`
- CLI:
  - `node measure.mjs run --label <name> --minutes 20 --interval 5 [--url ws://127.0.0.1:42069] --password-from-obs-config [<config root>]`. It writes `certifried/measurements/<YYYY-MM-DD>-<label>.json` = `{label, startedAt, summary, audio, env:{cores, os}}` and appends one row to the measurements README.
  - `node measure.mjs compare <baseline.json> <candidate.json> [--require-ram-below]`. It prints the reasons and exits with 0 for a pass and 1 for a fail.

- [ ] **Step 1: Write failing tests**
  - `obs-auth.test.mjs`: `obsAuth('supersecretpassword', 'lM1GncleQOaCu9lT1yeUZhFYnqhsLLP1G5lAGo3ixaI=', '+IxH4CnCiqpX1rM9scsNynZzbOe4KhDeYcTNS3PDaeY=') === '1Ct943GAT+6YQUUX47Ia/ncufilbe6+oD6lY+5kaCu4='` (computed independently in Python).
  - `processes.test.mjs`: a 3-process JSON fixture, including one with `CPU: null`, gives `cpuSec 0`, and MB = bytes / 1048576 rounded to 0.1. A single-object JSON (PowerShell's output for one process) still returns an array.
  - `summary.test.mjs`:
    - Two samples 10 s apart: renderTotalFrames 0→600, renderSkipped 0→6, so `renderSkippedPct === 1`.
    - **Counter reset (Review Focus 5):** samples with renderTotal 0→600, then 0 (restart), then 600, and renderSkipped 0→6→0→3, give `renderSkippedPct === 0.75` (9/1200 × 100) and nothing negative.
    - CPU: a group's cpuSec rising by 8 over 10 s on 4 cores gives `avgCpuPct === 20`.
  - `obslog.test.mjs`: a fixture with 2 buffering lines (21 then total 42; 21 then total 64) gives `{events: 2, maxTotalMs: 64}`. A log with none gives `{events: 0, maxTotalMs: 0}`.
  - `compare.test.mjs`:
    - The tolerance is +0.1 percentage points per skipped metric, so candidate render 0.25 vs baseline 0.10 fails with a reason naming `renderSkippedPct`.
    - Equal values pass.
    - With `requireRamBelow`, candidate `totalAvgPrivMB` 2000 vs baseline 1900 fails.
  - `measure.test.mjs`: run the output writer with a summary built from a config whose websocket password is `p@ss-XYZ`. The written JSON and README row must not contain `p@ss-XYZ`.
- [ ] **Step 2:** Run `node --test "certifried/tools/measure/**/*.test.mjs"` (ruling R10) and expect FAIL (modules not found).
- [ ] **Step 3:** Implement the libs per the Interfaces.
  - `summarize` handles a reset by accumulating deltas per consecutive sample pair and treating a decrease as a new segment, so the delta from the post-reset value is the counter itself.
  - `connectObs` reads the password only from `<config root>/plugin_config/obs-websocket/config.json` (`server_password`), and only when `--password-from-obs-config` is given. The default root is `%APPDATA%\obs-studio`.
- [ ] **Step 4:** Run `node --test "certifried/tools/measure/**/*.test.mjs"` and expect PASS.
- [ ] **Step 5: Commit.** `feat(measure): session measurement and comparison tool`

### Task 3: Baseline measurement (spec 10.8): owner session, G3

- [ ] **Step 1:** Ask the owner for a 20-minute recording-only session: stock OBS 33.0.3 and Electron Studio running as usual, the usual game, the IN-GAME scene, recording started, **not live**. Record which game, the OBS profile/collection names, and whether Veyra or Game Direct was the active source.
- [ ] **Step 2:** Run `node certifried/tools/measure/measure.mjs run --label baseline-stock-obs --minutes 20 --interval 5 --url ws://127.0.0.1:42069 --password-from-obs-config` after recording starts.
- [ ] **Step 3: Verify.** The file `certifried/measurements/<date>-baseline-stock-obs.json` exists, `summary.durationS` is ≥ 1190, and groups `obs` and `studio` are both non-empty.
- [ ] **Step 4: Commit.** `chore(measure): baseline on stock OBS + Electron Studio`

### Task 4: Rebrand transformer and rules

**Files:** `certifried/build/rebrand-lib.mjs`, `rebrand.mjs`, `rebrand-rules.json`, `rebrand-lib.test.mjs`, `certifried/BRANDING.md`, `certifried/PATCHES.md`, `certifried/branding/*`

**Interfaces (Produces):**
- Rule = `{id: string, file: string, find?: string, replace?: string, count?: number, fileFrom?: string, why: string}`. Either a literal find/replace with an exact count, or `fileFrom` (overwrite `file` with a file from `certifried/`).
- `ruleStatus(text: string, rule): 'pending'|'applied'|'mismatch'`:
  - `pending` when the count of `find` equals `count`.
  - `applied` when there are 0 finds and `replace` occurs at least `count` times.
  - `mismatch` otherwise.
- `applyRules(root: string, rules: Rule[], {write: boolean}): {ok: boolean, results: Array<{id, file, status, found: number}>}`. It is all-or-nothing: no file is written unless every rule is `pending` or `applied`.
- CLI `node certifried/build/rebrand.mjs --apply|--check|--report`. It exits 0 when ok and 2 on any mismatch or missing file, printing `id file expected found` per failing rule. `--report` lists every `"obs-studio` / `"OBS` literal in `frontend/` with its file:line, to help write rules.

- [ ] **Step 1: Write failing tests** in `rebrand-lib.test.mjs`, using a temp dir fixture:
  - A pending rule gets applied and the file content changes.
  - Running again reports `applied` and leaves the file untouched.
  - **Review Focus 2:** a rule with count 2 when the file has 3 finds gives `ok=false`, status `mismatch`, and no file is written, including the other, valid rules' files.
  - A missing file gives `mismatch`.
  - A `fileFrom` rule overwrites the file byte-for-byte. When the target already equals the source it reports `applied`.
  - The CLI exit code is 2 on mismatch, checked via `spawnSync`.
- [ ] **Step 2:** Run `node --test certifried/build/rebrand-lib.test.mjs` and expect FAIL.
- [ ] **Step 3:** Implement `rebrand-lib.mjs` and `rebrand.mjs`.
- [ ] **Step 4:** Run the tests and expect PASS.
- [ ] **Step 5:** Read the OBS Project's published trademark guidance for forks. Record the exact allowed attribution wording, with the source URL and date, in `BRANDING.md`. If attribution such as "built on OBS Studio" is not clearly allowed, the About box says "Built on open-source software. See Help → Licences."
- [ ] **Step 6: Write `rebrand-rules.json`** against tag 33.0.3. Use `--report` to get exact strings and counts, and set every `count` to the found value. Required rules:
  - `cmake/common/bootstrap.cmake`:
    - `OBS_PRODUCT_NAME` → `"CertiFried Studio"`
    - `OBS_COMPANY_NAME` → `"CertiFried"`
    - `OBS_WEBSITE` → `"https://github.com/<owner>/certifried-studio-app"`
    - `OBS_COMMENTS` → `"Free streaming and recording app"`
    - `OBS_LEGAL_COPYRIGHT` → `"(C) Lain Bailey and OBS contributors; (C) CertiFried contributors"`
  - `frontend/CMakeLists.txt`: OUTPUT_NAME `obs64` → `certifried-studio`.
  - Root `CMakeLists.txt`: `add_subdirectory(plugins)` → `add_subdirectory(plugins)\nadd_subdirectory(certifried/plugins)`.
  - `frontend/obs-main.cpp`: `bool opt_disable_updater = false;` → `bool opt_disable_updater = true;`.
  - `frontend/widgets/OBSBasic.cpp` `UpdateTitleBar`:
    - `name << "OBS ";` → `name << "CertiFried Studio ";`
    - `name << "Studio ";` → `name << "(Studio Mode) ";`
  - Config folder: every `"obs-studio/` and `"obs-studio"` literal used as a **config path** in `frontend/` becomes `"certifried-studio-app/` or `"certifried-studio-app"`. The master tree had them in OBSApp.cpp, OBSApp_Themes.cpp, dialogs/OBSLogViewer.cpp, obs-main.cpp, plugin-manager/PluginManager.cpp, utility/CrashHandler.cpp, utility/CrashHandler_Windows.cpp and widgets/OBSBasic_MainControls.cpp; confirm on 33.0.3. **Excluded, with the reason in PATCHES.md:**
    - `plugin-manager/PluginModuleLoader_Windows.cpp`: shared ProgramData plugins.
    - (superseded by ruling R14: `importer/OBSImporter.cpp` IS renamed, rule C16.)
    - `utility/GoLiveAPI_PostData.cpp` and `utility/models/multitrack-video.hpp`: client identifiers.
    - `updater/updater.cpp`: unused.
    - `libobs-d3d11/*` and `plugins/obs-ffmpeg/*`: not ours, or not paths.
  - Calls home:
    - Remove the patron fetch in `frontend/dialogs/OBSAbout.cpp` (URL `https://obsproject.com/patreon/about-box.json`).
    - Make the crash-upload path unreachable: `enableCrashUpload` must be false at its call site, and `crashUploadURL` in `utility/CrashHandler.cpp` must not be used.
    - Hide or remove the Help-menu log-upload actions. The log upload posts to `https://obsproject.com/logs/upload` from `widgets/OBSBasic_MainControls.cpp`.
    - Choose the smallest literal edit for each, and note it in PATCHES.md.
  - Icons and logos: `fileFrom` rules for the frontend's Windows `.ico` and the OBS logo images used by the main window, tray and About box, sourced from `certifried/branding/`. Make `app.ico` from Electron Studio's `desktop/studio/build/icon.ico` in the CertiFriedUtility repo, and render the PNGs from it at the sizes the replaced files have.
  - `frontend/data/locale/en-US.ini`: only the keys shown in the title bar, tray tooltip, About box and "already running" dialog get rebranded. The full review of all 50 "OBS" strings is stage 4.
- [ ] **Step 7: Verify.** `node certifried/build/rebrand.mjs --check` exits 0 on the clean 33.0.3 tree, `--apply` exits 0, `--check` again exits 0 (all `applied`), and `git stash` restores the pristine tree.
- [ ] **Step 8:** Fill in PATCHES.md with one line per rule id: file, what changed, why. Add a section "CMake overrides (no file edits)": `ENABLE_WHATSNEW=OFF`, `ENABLE_SERVICE_UPDATES=OFF`, `OBS_VERSION_OVERRIDE=<version>`, `CF_UPDATE_REPO=<owner>/certifried-studio-app`, and the client IDs and `GPU_PRIORITY_VAL` left unset with the reason. Note: don't commit the applied tree, only the tool and rules.
- [ ] **Step 9: Commit.** `feat(build): rebrand transformer, rules and branding assets`

### Task 5: Version and packaging (official overlay)

**Files:** `certifried/build/version.mjs`, `package-lib.mjs`, `package.mjs`, `official-required.json`, `ours.json`, tests `version.test.mjs`, `package-lib.test.mjs`

**Interfaces (Produces):**
- `computeVersion({upstreamTag: string, commitsSince: number}): string` returns `` `${upstreamTag}-cf.${commitsSince}` ``. CLI `node version.mjs` prints the version. It finds the tag with `git describe --tags --abbrev=0 --match "[0-9]*.[0-9]*.[0-9]*"` and counts with `git rev-list --count <tag>..HEAD`.
- `official-required.json` lists these paths, relative to the zip's top folder:
  - `bin/64bit/obs.dll`, `bin/64bit/libobs-d3d11.dll`, `bin/64bit/obs-frontend-api.dll`
  - `core/win-capture/data/graphics-hook64.dll`, `core/win-capture/data/graphics-hook32.dll`
  - `core/win-capture/data/inject-helper64.exe`, `core/win-capture/data/inject-helper32.exe`
  - `core/win-capture/data/get-graphics-offsets64.exe`, `core/win-capture/data/get-graphics-offsets32.exe`
  - `core/win-dshow/data/obs-virtualcam-module64.dll`, `core/win-dshow/data/obs-virtualcam-module32.dll`
- `ours.json`: `{"add": ["bin/64bit/certifried-studio.exe", "bin/64bit/certifried-studio.pdb", "data/obs-studio/**", "core/rtmp-services/**", "core/certifried-bridge/**"], "remove": ["bin/64bit/obs64.exe", "bin/64bit/obs64.pdb", "bin/64bit/updater.exe"]}`. Confirm each path against the 33.0.3 zip and our install tree before committing; module folders follow the `core/<module>/` layout seen in installed 33.0.3.
- `planOverlay(officialFiles: string[], builtFiles: string[], ours, required: string[]): {fromOfficial: string[], fromBuild: string[], removed: string[], errors: string[]}`. `errors` covers:
  - a required file missing from the official set;
  - a required file that would be overwritten by an `add` match;
  - an `add` pattern matching nothing in the build.
- `hasGpuPriority(buf: Buffer): boolean` returns true when the ASCII string `D3D11 GPU priority setup success` is present. It is only compiled in when `GPU_PRIORITY_VAL` is set, and it is present in the installed official 33.0.3 DLL.
- `sha256File(path): Promise<string>` returns lowercase hex.
- CLI `node package.mjs --official-zip <zip> --expected-sha256 <hex> --build <install dir> --out out/package`. It:
  - verifies the zip digest first and stops if it doesn't match;
  - extracts, applies the overlay and runs `hasGpuPriority` on the packaged `libobs-d3d11.dll`, failing if it's false;
  - writes `out/package/certifried-manifest.json` = `{version, upstream, official: {zip, sha256}, files: {path: "official"|"ours"}}`.

- [ ] **Step 1: Write failing tests**
  - `computeVersion({upstreamTag: '33.0.3', commitsSince: 4}) === '33.0.3-cf.4'`.
  - `planOverlay`:
    - (a) the normal case puts exe/data/rtmp-services/bridge in `fromBuild`, `obs64.exe` in `removed`, and `libobs-d3d11.dll` in `fromOfficial`;
    - (b) official set missing `graphics-hook64.dll` gives an error naming it;
    - (c) an `add` of `bin/64bit/*.dll` overlapping a required file gives an error;
    - (d) an `add` pattern with no build match gives an error.
  - `hasGpuPriority`: true for `Buffer.from('xxD3D11 GPU priority setup successyy')`, false for `Buffer.from('D3D11 GPU priority setup failed')`.
- [ ] **Step 2:** Run `node --test "certifried/build/**/*.test.mjs"` and expect FAIL.
- [ ] **Step 3:** Implement. Use `tar -xf` (bsdtar ships with Windows) for zip extraction, and simple `*`/`**` matching for globs.
- [ ] **Step 4:** Run the tests and expect PASS.
- [ ] **Step 5: Real check (G1).** Run `gh release download 33.0.3 -R obsproject/obs-studio -p "OBS-Studio-33.0.3-Windows-x64.zip" -D out/official`, then `node -e` with `hasGpuPriority` on the extracted `libobs-d3d11.dll`. It prints `true`.
- [ ] **Step 6: Commit.** `feat(build): version scheme and official-binary overlay packaging`

### Task 6: No-call-home URL scan

**Files:** `certifried/build/scan-urls.mjs`, `allowed-urls.json`, `scan-urls.test.mjs`

**Interfaces (Produces):**
- `extractUrls(buf: Buffer): string[]` covers both ASCII and UTF-16LE `https?://` strings, deduplicated.
- `findViolations(urlsByFile: Record<string, string[]>, allowed: Array<{url: string, reason: string}>): Array<{file, url}>`. A violation is any URL whose host is `obsproject.com` or ends in `.obsproject.com` and is not listed exactly.
- CLI `node scan-urls.mjs <package dir>` scans every `.exe` and `.dll` we build. That set is `fromBuild` in `certifried-manifest.json`; official files are out of scope because they are unmodified upstream. It exits 1 on any violation.

- [ ] **Step 1: Write failing tests.**
  - The ASCII buffer `"..https://obsproject.com/logs/upload\0.."` yields that URL.
  - The UTF-16LE encoding of `https://auth.obsproject.com/x` yields it.
  - `findViolations` flags `https://obsproject.com/logs/upload` and ignores an allowlisted `https://obsproject.com/kb` and `https://github.com/x`.
- [ ] **Step 2:** Run the tests and expect FAIL. **Step 3:** Implement. **Step 4:** Run the tests and expect PASS.
- [ ] **Step 5:** `allowed-urls.json` starts empty. Add only URLs that open in the user's browser on a user click (for example Help → Knowledge Base), each with a reason.
- [ ] **Step 6: Commit.** `feat(build): scan built binaries for obsproject.com calls`

### Task 7: certifried-bridge plugin with the updater

**Files:** everything under `certifried/plugins/` (see File structure)

**Interfaces (Produces):**
- `struct CfVersion { int major, minor, patch, cf; };`
  - `std::optional<CfVersion> parseVersion(std::string_view s);` accepts `^v?(\d+)\.(\d+)\.(\d+)-cf\.(\d+)$`.
  - `int compareVersions(const CfVersion &a, const CfVersion &b);` returns <0, 0 or >0, comparing major, minor, patch, then cf.
- `enum class Channel { Stable, Beta };`
  - `struct ReleaseAsset { std::string name, url, sha256; };` (sha256 is lowercase hex, empty if there's no digest)
  - `struct ReleaseInfo { CfVersion version; bool prerelease; std::optional<ReleaseAsset> installer; };`
  - `std::vector<ReleaseInfo> parseReleases(const std::string &githubJson);` reads GitHub's `/repos/{repo}/releases` JSON. It uses `tag_name`, `prerelease`, and the asset named `CertiFried-Studio-<version>-Setup.exe` with `digest` (`"sha256:<hex>"`). It skips drafts and unparseable tags.
  - `std::optional<ReleaseInfo> pickUpdate(const std::vector<ReleaseInfo> &, const CfVersion &current, Channel);` returns the newest release that is greater than current and allowed by the channel (Stable means `!prerelease`). Releases without an installer or with an empty sha256 are ignored.
- `std::optional<CfVersion> rollbackTarget(const std::vector<CfVersion> &installed, const CfVersion &current);` returns the highest installed version below current.
- `bool verifyFileSha256(const std::string &path, const std::string &expectedHex);`
- Storage, under `<config root>/plugin_config/certifried-bridge/` via `obs_module_config_path`:
  - `updater.json` `{channel: "stable"|"beta", lastCheck: <unix s>}`
  - `pending/CertiFried-Studio-<v>-Setup.exe` + `pending.json {version, sha256}`
- `installed/<v>.exe` is written by the installer (Task 8) under `<config root>\updates\installed\`.
- Behaviour:
  - Check on load, then every 6 h, against `https://api.github.com/repos/${CF_UPDATE_REPO}/releases?per_page=20` (`CF_UPDATE_REPO` is a compile definition from CMake).
  - Download, then `verifyFileSha256`. On a mismatch, delete and log `[certifried-bridge] update rejected: hash mismatch`.
  - On `OBS_FRONTEND_EVENT_EXIT`, if `pending.json` verifies, launch the installer detached with `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /RELAUNCH=1 /LOG=<root>\updates\last-install.log` (ruling R29: the installer restarts the app when done; at the next start the bridge reads `install-attempt.json` and tells the user if the update did not install).
  - The Tools-menu action `CertiFried updates…` opens a dialog with: channel selector, "Check now", status line, "Roll back to <v>" (shown only when `rollbackTarget` exists; runs `installed/<v>.exe` the same way on exit; never offered below 33.0.3-cf.37, the first installer with the R29 backup and restart), and "Open releases page".
- The log line `[certifried-bridge] loaded <version>` is written on module load. The smoke test relies on it.

- [ ] **Step 1: Write failing tests.** These are CTest executables with plain `assert`-style checks; a non-zero return means fail.
  - `test-version.cpp`:
    - `parseVersion("v33.0.3-cf.4")` gives {33,0,3,4}.
    - `parseVersion("33.1.0-beta1")` gives nullopt.
    - `compareVersions(33.0.3-cf.10, 33.0.3-cf.9) > 0`.
    - `compareVersions(33.1.0-cf.1, 33.0.3-cf.99) > 0`.
  - `test-releases.cpp`, using a JSON fixture with 4 releases (v33.0.3-cf.5 stable, v33.0.3-cf.7 prerelease, v33.0.3-cf.6 stable with an asset lacking `digest`, and a draft):
    - Stable from cf.4 picks cf.5. The cf.6 release has no digest, which is **Review Focus 1**.
    - Beta from cf.4 picks cf.7.
    - Stable from cf.5 picks nothing.
  - `test-update-store.cpp`:
    - `rollbackTarget({cf.3, cf.5, cf.6}, cf.6)` gives cf.5; `rollbackTarget({cf.6}, cf.6)` gives nullopt.
    - `verifyFileSha256` on a temp file `"ab"` with `"fb8e20fc2e4c3f248c60c39bd652f3c1347298bb977b8b4d5903b85055620603"` is true, and with one changed hex digit is false (**Review Focus 1**).
- [ ] **Step 2:** Configure and build with tests: `cmake --preset windows-x64 -DENABLE_WHATSNEW=OFF -DENABLE_SERVICE_UPDATES=OFF -DCF_UPDATE_REPO=<owner>/certifried-studio-app -DOBS_VERSION_OVERRIDE=$(node certifried/build/version.mjs)` (after `rebrand.mjs --apply`), then `cmake --build --preset windows-x64 --config RelWithDebInfo --target certifried-bridge-tests`. Expect a compile FAIL with missing symbols.
- [ ] **Step 3:** Implement the version, releases and update-store sources. Use nlohmann_json if `find_package(nlohmann_json)` resolves from OBS deps; otherwise use Qt's `QJsonDocument`, since Qt6::Core is linked anyway. Use `QCryptographicHash::Sha256` for hashing.
- [ ] **Step 4:** Run `ctest --test-dir build_x64/certifried/plugins -C RelWithDebInfo` (ruling R22) and expect 3/3 passed.
- [ ] **Step 5:** Implement `updater.cpp`, `updates-dialog.cpp` and `plugin-main.cpp`. Network calls use Qt6::Network (`QNetworkAccessManager`), are made only by the updater, and only to `api.github.com` and the asset URL GitHub returns.
- [ ] **Step 6:** Build the full tree with `cmake --build --preset windows-x64 --config RelWithDebInfo`, then `cmake --install build_x64 --config RelWithDebInfo --prefix out/install`. `out/install/core/certifried-bridge/` exists, and `out/install/bin/64bit/certifried-studio.exe` exists. In the configure output, confirm that Twitch/YouTube/Restream integrations are reported disabled, because no client IDs are set.
- [ ] **Step 7: Commit.** `feat(bridge): plugin skeleton with GitHub Releases updater and rollback`

### Task 8: Installer (Inno Setup, per-user)

**Files:** `certifried/installer/certifried-studio.iss`, `certifried/tests/installer-test.ps1`

**Interfaces:**
- Consumes `out/package/` (Task 5) and the version (`/DAppVersion=<v>`).
- Produces `out/installer/CertiFried-Studio-<v>-Setup.exe` and `out/installer/CertiFried-Studio-<v>-Portable.zip`. The portable zip is the package plus an empty `portable_mode.txt` at its root, which OBS checks at `BASE_PATH "/portable_mode.txt"`.

Fixed values:
- `AppId={{8F3C2A51-6B7D-4E2F-9A10-3C5D7E9B1F42}`, `PrivilegesRequired=lowest`, `DefaultDirName={localappdata}\Programs\CertiFried Studio App`.
- `DefaultGroupName=CertiFried Studio (new)`, `CloseApplications=yes`, `RestartApplications=no`. No signing.
- The licence page shows `COPYING` plus `certifried/README.md`'s licence section.

Behaviour:
- **Backup:** before files are copied, if `{userappdata}\certifried-studio-app` exists, copy it to `{userappdata}\certifried-studio-app\backups\<yyyy-mm-dd_hhnnss>-before-<v>\`. Exclude `backups`, `updates`, `logs`, `crashes` and `profiler_data`, and the obs-browser cache folders (R29). Copy with robocopy (paths over 260 characters). If the backup fails, stop before installing anything (R29). Keep the newest 5 backups (spec 10.7).
- **Copy OBS settings:** a task checkbox, "Copy my OBS Studio settings (scenes, profiles, plugin settings). OBS Studio itself is not changed." It is checked by default only when `{userappdata}\certifried-studio-app` does not exist and `{userappdata}\obs-studio` does. It copies (never moves) `basic\`, `global.ini`, `user.ini` if present, `plugin_config\` (without obs-browser caches) and `scripts\`, and points script paths in the copied collections from `obs-studio/scripts/` to the copy (R29).
- The installer copies itself to `{userappdata}\certifried-studio-app\updates\installed\<v>.exe`, keeping the newest 3.
- **Virtual camera:** an unchecked task, "Register the virtual camera (asks for administrator)". When chosen, it runs the packaged `virtualcam-install.bat` with `runas`. It is disabled with a note when a virtual camera is already registered (stock OBS); detect this by the CLSID registered in `plugins/win-dshow/virtualcam-module` (read the GUID from the source). On uninstall, it is unregistered only if this installer registered it.
- **Uninstall:** removes the app folder and shortcuts. It asks "Also remove my CertiFried Studio settings?" with a default of No. It never touches `%APPDATA%\obs-studio`, `%APPDATA%\CertiFried Studio`, or `%LOCALAPPDATA%\Programs\CertiFried Studio`.

- [ ] **Step 1: Write the failing test** `installer-test.ps1 -Installer <exe>`. It runs on a disposable runner or VM, not on the owner's PC. It:
  - creates `%APPDATA%\obs-studio\basic\scenes\Fixture.json` with `{"name":"Fixture"}` and `global.ini`, and records a SHA-256 of every file under `%APPDATA%\obs-studio`;
  - installs with `/VERYSILENT /SUPPRESSMSGBOXES /TASKS="copyobs"`;
  - asserts the files are installed and settings were copied: `%LOCALAPPDATA%\Programs\CertiFried Studio App\bin\64bit\certifried-studio.exe` and `%APPDATA%\certifried-studio-app\basic\scenes\Fixture.json` exist;
  - asserts `updates\installed\<v>.exe` exists, then re-runs the installer and asserts exactly 1 folder under `backups\`;
  - silently uninstalls with `/VERYSILENT`, then asserts the app folder is gone and `%APPDATA%\certifried-studio-app\basic` still exists;
  - asserts the `%APPDATA%\obs-studio` hashes are identical before and after (**Review Focus 4**).
  It exits 1 on the first failed assert, printing which one.
- [ ] **Step 2:** Run the test against a stub installer built from an empty `.iss` and expect FAIL.
- [ ] **Step 3:** Write `certifried-studio.iss`. Use Pascal `[Code]` for the backup, the OBS copy (recursive FindFirst/FindNext copy) and the pruning.
- [ ] **Step 4:** Build with `iscc /DAppVersion=<v> /DPackageDir=out\package certifried\installer\certifried-studio.iss`, run `installer-test.ps1`, and expect `PASS` with exit 0.
- [ ] **Step 5: Commit.** `feat(installer): per-user Inno Setup installer with backups and OBS settings copy`

### Task 9: Smoke test

**Files:** `certifried/tests/smoke/smoke.mjs`, `certifried/tests/smoke/fixture/config/certifried-studio-app/…`

The fixture includes:
- `basic/profiles/Smoke/basic.ini`: simple output mode, recording format `hybrid_mp4`, encoder x264 ultrafast, 1280×720 at 30 fps.
- `basic/scenes/Smoke.json`: one color source.
- `plugin_config/obs-websocket/config.json`: server enabled, port 4455, auth on. The password placeholder `__PW__` is replaced per run with a random value that is never printed.
- `user.ini`: profile and collection set to Smoke, and the first-run wizard off. Copy the 33.0.3 key names from a real config.

**Interfaces:**
- Consumes `out/package` and `connectObs` from Task 2.
- CLI `node certifried/tests/smoke/smoke.mjs --package out/package` exits 0 on pass and 1 on fail, printing each check as `PASS|FAIL <name>`.

Checks:
1. **portable-config:** after launching `bin/64bit/certifried-studio.exe --multi --profile Smoke --collection Smoke` (cwd `bin/64bit`, package in portable mode), `config/certifried-studio-app/logs/` gets a log and `config/obs-studio/` is never created.
2. **websocket:** connected within 60 s; `GetVersion` succeeds.
3. **title:** the main window title starts with `CertiFried Studio `.
4. **record:** `StartRecord`, wait 10 s, `StopRecord`. The `outputPath` file exists, is larger than 100 KB, and bytes 4–7 are `ftyp`.
5. **stats:** `GetStats.renderTotalFrames` > 250.
6. **bridge-loaded:** the log contains `[certifried-bridge] loaded `.
7. **modules:** the log contains no `Failed to load module` line, except entries in `fixture/allowed-module-failures.txt`. That file starts empty; add an entry only with a reason such as "no GPU on runner".
8. **no-network (Review Focus 3):** every second while running, `Get-NetTCPConnection -OwningProcess <pid>`. No connection may have a RemoteAddress other than `127.0.0.1`, `::1` or `0.0.0.0`.
9. **clean-exit:** `CloseMainWindow()`, then the process exits within 30 s. If not, FAIL; only then kill it so the runner continues.

- [ ] **Step 1:** Write `smoke.mjs` with checks 1–9, and the fixture.
- [ ] **Step 2:** Run it on the owner's PC against `out/package` in a scratch copy, which is portable so it doesn't touch the owner's settings. Expect all PASS. Ask the owner first, because it opens a window briefly. It must not run while the owner is live.
- [ ] **Step 3:** If OBS cannot create a D3D11 device on a GitHub runner (log `Failed to initialize video`), keep the smoke step in CI as `continue-on-error: true`. Make the promote workflow (Task 10) require a `smoke-<version>.txt` PASS file attached to the release, produced by running smoke on the owner's PC with `--attach-to-release v<version>`, which uploads the file via `gh release upload`. Record which path applies in PATCHES.md.
- [ ] **Step 4: Commit.** `test(smoke): end-to-end smoke test of the packaged app`

### Task 10: CI, upstream watcher and promotion (G2)

**Files:** `.github/workflows/certifried-build.yaml`, `certifried-upstream-watch.yaml`, `certifried-promote.yaml`

**certifried-build.yaml**
- Triggers: `push` to `main`, `workflow_dispatch` with input `publish: boolean`. Runner: `windows-2025-vs2026` (ruling R17). Permissions: `contents: write`.
- Steps:
  1. Checkout with `fetch-depth: 0` and `submodules: recursive`. Set up Node 22.
  2. `node --test "certifried/**/*.test.mjs"`.
  3. `node certifried/build/rebrand.mjs --apply`.
  4. Read the version from `node certifried/build/version.mjs`.
  5. Configure with the overrides from PATCHES.md, using `actions/cache` for `.deps`. Build RelWithDebInfo. Run `ctest -R certifried`. Install to `out/install`.
  6. `gh release download <upstream tag> -R obsproject/obs-studio -p "OBS-Studio-<tag>-Windows-x64.zip"`. Get the expected digest from `gh api repos/obsproject/obs-studio/releases/tags/<tag> --jq '.assets[]|select(.name==…)|.digest'`.
  7. Run `package.mjs`, `scan-urls.mjs`, then `smoke.mjs` (per Task 9 step 3), then `iscc` (install with `choco install innosetup -y` if `iscc` is missing), then `installer-test.ps1`.
  8. Upload the installer, portable zip and `SHA256SUMS.txt` as artifacts.
  9. If `publish` is set, or on a `sync/*` dispatch: `gh release create v<version> --prerelease --target <sha> --title "CertiFried Studio <version> (beta)"` with the 3 files.
- **Review Focus 2:** a rebrand mismatch fails the job at the `--apply` step, before anything is built or published.

**certifried-upstream-watch.yaml**
- Triggers: `schedule: cron "0 9 * * *"` and `workflow_dispatch`. Permissions: `contents: write`, `issues: write`, `actions: write`.
- Steps:
  1. `tag=$(gh api repos/obsproject/obs-studio/releases/latest --jq .tag_name)`. This endpoint returns only non-prerelease releases.
  2. Stop if `git merge-base --is-ancestor $tag origin/main` or a remote branch `sync/$tag` exists.
  3. Otherwise: `git fetch upstream refs/tags/$tag:refs/tags/$tag`, then `git switch -c sync/$tag origin/main`, then `git merge --no-ff $tag -m "merge upstream $tag"`.
  4. **On conflict:** collect `git diff --name-only --diff-filter=U`, `git merge --abort`, and open the issue "Upstream $tag: merge conflict" with the file list. Skip this if an open issue with that title already exists. Exit 0; nothing is pushed or shipped.
  5. **On a clean merge:** `git submodule update --init --recursive`, then `node certifried/build/rebrand.mjs --check`. If that fails, open the issue "Upstream $tag: rebrand rules need updating" with the report.
  6. Push `sync/$tag` either way, so the branch can be inspected.
  7. If both steps passed, run `gh workflow run certifried-build.yaml --ref sync/$tag -f publish=true`. Pushes made with `GITHUB_TOKEN` do not trigger workflows; `workflow_dispatch` does (GitHub docs, "When GITHUB_TOKEN triggers workflow runs").
- Veyra upstream watching is added in stage 5.

**certifried-promote.yaml**
- Trigger: `workflow_dispatch` with input `release_tag`. Only users with write access can run it, which is just the owner.
- Steps:
  1. Assert the release exists and is a prerelease.
  2. If Task 9 step 3 applies, assert `smoke-<version>.txt` is attached and contains `RESULT PASS`.
  3. Fast-forward `main` to the release's target commit with `git merge --ff-only <sha>`; if it can't fast-forward, fail with "main has moved; rebuild from main".
  4. Push `main`. `gh release edit <tag> --prerelease=false --latest`.

Steps:
- [ ] **Step 1:** Write the 3 workflows.
- [ ] **Step 2 (G2):** With the owner's yes:
  - `gh repo create <owner>/certifried-studio-app --public --source . --remote origin`, then `git push origin main --tags` and push the `33.0.3` tag.
  - Disable every upstream workflow: for each file in `.github/workflows/` not starting with `certifried-`, run `gh workflow disable <file>`. This is a repository setting, not a file edit.
- [ ] **Step 3: Verify** with `gh workflow run certifried-build.yaml -f publish=true`. The run is green and a prerelease `v33.0.3-cf.<n>` exists with 3 assets. `gh workflow run certifried-upstream-watch.yaml` logs "up to date" for 33.0.3.
- [ ] **Step 4: Verify the conflict path once.** In a throwaway local clone, make an edit to `frontend/widgets/OBSBasic.cpp` that conflicts with upstream 33.1.0's changes, and run the watcher's merge script steps locally. The issue body content is produced and the merge is aborted. If 33.1.0 isn't out, simulate with any two conflicting local commits.
- [ ] **Step 5: Commit** each workflow as it's created: `ci: build, upstream watcher and owner promotion workflows`

### Task 11: Owner acceptance on the owner's PC (G4, G5)

- [ ] **Step 1:** Promote nothing yet. The owner installs the beta (`CertiFried-Studio-<v>-Setup.exe`, "Run anyway" on SmartScreen) with "Copy my OBS Studio settings" ticked. Expected: the app opens titled `CertiFried Studio <v> - Profile: … - Scenes: …`, with the owner's scenes, sources and audio intact.
- [ ] **Step 2:** Electron Studio still reaches the app via the copied obs-websocket settings (port 42069). Check its OBS status shows connected, and one scene switch from Studio works.
- [ ] **Step 3:** Repeat the Task 3 session in the new app: same game, same scene, 20 minutes recording-only, `--label stage1-app`. Then run `node measure.mjs compare certifried/measurements/<date>-baseline-stock-obs.json certifried/measurements/<date>-stage1-app.json`. Expected: exit 0. RAM is not required in stage 1.
- [ ] **Step 4:** Game capture works in one anti-cheat title the owner plays, for example Fortnite.
  - If the owner runs the app elevated once (right-click, Run as administrator), its log shows `D3D11 GPU priority setup success`.
  - (G5, optional) Register the virtual camera from the installer and see it in Discord or Zoom.
- [ ] **Step 5:** Test the update path:
  - The owner switches the channel to Beta in Tools → CertiFried updates….
  - Publish a second beta (any trivial commit, for example a PATCHES.md line).
  - The app downloads it, installs it on quit and restarts on the new version.
  - "Roll back" then returns to the previous version with settings intact, and a new `backups\` folder exists.
- [ ] **Step 6:** Record the results in `certifried/measurements/README.md`. Ask the owner whether to promote. On a yes, run `gh workflow run certifried-promote.yaml -f release_tag=v<version>`.
- [ ] **Step 7:** Update memory `project_certifried_one_app_idea.md`: stage 1 done, repo URL, version.

---

## Later stages (each gets its own plan when stage 1 is accepted)

- **Stage 2, Studio inside the app** (spec 6.3, 6.4, 8):
  - certifried-bridge supervision and the job object.
  - studio-engine on bundled Node LTS, which needs N-API prebuild checks.
  - The `window.studio` WebSocket shim and one Studio dock plus the server web docks.
  - The mic tap via `obs_source_add_audio_capture_callback` producing 16 kHz PCM16.
  - Native sound playback.
  - safeStorage → DPAPI migration.
  - The mutual-exclusion mutex with Electron Studio, and repointing the "Set up OBS" modules.
  - 10.5 local security (127.0.0.1, token, Host/Origin checks).
  - App-generated obs-websocket password.
  - Passes when the RAM check (`--require-ram-below`) passes against the baseline.
- **Stage 3, performance guard** (6.6, 8, 10.1 advice, 10.9): tiering table, live stats, live-safe fixes, freeze warnings, Windows checks, the elevated-start offer, and plugin-crash flags (10.4).
- **Stage 4, import and installer polish** (6.2, 10.2, 10.3, 10.6):
  - First-run wizard and Electron Studio settings import.
  - Optional modules via the Plugin Manager on low tiers, with a "turn module back on" notice.
  - Review of the remaining en-US "OBS" strings, the plain-MP4 → hybrid MP4 offer, and "Create diagnostics file".
  - The virtual-camera prompt moves from the installer into the app.
  - The opt-in beta for other streamers if the owner decides.
- **Stage 5, Veyra** (6.5): headless mode in the Veyra fork, the veyra-source plugin with a D3D12→D3D11 shared texture, NVIDIA-allowed runtimes only, the Veyra upstream watcher, and the NVIDIA notice and marks decisions.
