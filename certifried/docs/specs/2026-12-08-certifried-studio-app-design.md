# CertiFried Studio (all-in-one) — design

Date: 2026-12-08. Status: owner said go ahead on 2026-12-10 and asked the designer to add anything still missing;
those final additions are section 10 (each can be overturned by the owner).
Owner = the CertiFried streamer who commissioned this; "Studio" below means today's Electron CertiFried Studio
(desktop/studio in the CertiFriedUtility repo, AGPL-3.0-or-later, 0.2.30 at the time of writing).

## 1. Intent and why

One free Windows application, named **CertiFried Studio**, that does everything OBS Studio, today's CertiFried Studio
and (optionally) Veyra do, so a streamer runs and manages one app instead of three. It is for the owner and for other
streamers, including people on weaker PCs who today report, with OBS: dropped frames, stutter, audio problems, and OBS
lock-ups / black screens / system restarts. It must run at least as well as OBS on the same PC, and better where
better defaults and live monitoring can prevent those problems.

## 2. Goals, non-goals, anti-goals

Goals
- One installer, one window, one tray icon, one name. Studio's screens, chat and activity feed are docks in that window.
- Everything OBS can do keeps working, including third-party OBS plugins and existing scene collections/profiles.
- Lighter than OBS + Studio today: Electron's browser (measured 873 MB, 7 processes, on the owner's PC) is gone.
- A **performance guard**: sensible defaults per PC on first run, live monitoring, and clear fixes before problems become freezes.
- OBS and Veyra releases are merged in automatically and safely: nothing ships unless it merges cleanly and passes the tests.

Non-goals (for now)
- macOS and Linux. Studio's integrations (Voicemeeter, NVIDIA Broadcast, Windows audio endpoints…) are Windows-only.
- Rewriting OBS's engine (rendering, encoding, threading).
- Rewriting Studio's background modules in C++ (may happen later module by module, only where measurement shows it pays).

Anti-goals (owner's words: failure even if it technically works)
- Any paywall, locked feature, account requirement to use features, or upsell. Everything stays free.
- Trading on the OBS name or logo (the "Streamlabs OBS" mistake). The app is CertiFried Studio.
- Ending up heavier or flakier than OBS (the Streamlabs Desktop outcome).

## 3. Constraints

- **Compatibility:** the app is a fork of an **official OBS Studio release** (currently 33.x; source zip in
  Downloads\obs-studio-master.zip is master, API 33.0.1, but the fork tracks release tags, not master). libobs and its
  plugin ABI stay unchanged so third-party plugins built for the matching OBS version load.
- **Licences:** OBS is GPL-2.0-or-later, Studio and our new code AGPL-3.0-or-later; the combined app is distributed under
  AGPL-3.0 with full source in a public repository (the CertiFried repo is public by owner rule; no secrets in it).
  Veyra is GPL-3.0 and stays a **separate program** (see 6.5).
- **NVIDIA runtimes (verified 2026-12-08 against the licence texts):** only official, unmodified public-SDK runtimes may be
  shipped (nvngx_dlss, the official nvngx_dlssg, nvngx_vsr/nvngx_truehdr from the RTX Video SDK), downloaded from NVIDIA by
  us, with: installer terms at least as protective as NVIDIA's; NVIDIA marks on the splash/about box **with NVIDIA's prior
  written approval of the sample** (2-week lead; silence = not approved); NVIDIA GPUs only; never made subject to an open
  source licence (kept as separate, unmodified files, excluded from the AGPL by an explicit notice, loaded only by the Veyra
  helper process). Never shipped: any nvngx_dlssnr build, the RTX 30/40 frame-gen unlock runtimes, dlssg-lite, ANR, and the
  NVIDIA Video Effects (nvidia-vfg) package. AMD FidelityFX and Intel XeSS unmodified binaries may be shipped.
  Supplement §4 asks for notice to NVIDIA before a "commercial" release: contacting NVIDIA is the owner's decision.
- **No cost:** builds, CI, hosting and updates must cost nothing (GitHub Actions on the public repo, GitHub Releases).
- **Trademark:** follow the OBS Project's trademark guidance for forks; no OBS name/logo in the product's name, icon or UI
  branding. Attribution text such as "built on OBS Studio" only if the guidance allows it (builder to check).
- **Coexistence (owner's decision 2026-12-08):** the app installs alongside a stock OBS without touching its settings (own
  config folder, registry keys, updater channel). With today's Electron Studio it is **never both at once**: each refuses
  to start while the other runs (shared named mutex / process check, with a clear message). The new app **takes over the
  same server pairing and settings** (same device, no re-pairing). Electron Studio stays installed as a fallback until the
  new app is stable, then is retired. Electron Studio already uses `%APPDATA%\CertiFried Studio`, so the new app's config
  folder must have a different name (builder picks) and imports from it.
- **Signing (owner's decision):** builds ship **unsigned** (no cost). Users see SmartScreen "Run anyway"; the installer
  page and docs say so plainly. OBS's own signed binaries reused per section 8 keep their OBS signatures.
- **Audience (owner's decision):** the owner is the only user until every delivery stage (section 7) is finished; then a
  public release. Every update reaches users only when the owner promotes it by hand.

## 4. Approaches considered

Product shape
- **A. Own app on OBS's engine and interface (chosen by the owner).** One installer/name; we maintain a fork.
- B. Plugins into the user's stock OBS. Rejected by the owner: still "OBS", can't trim or rebrand.

Engine compatibility
- **Keep compatibility with official OBS releases (chosen).** Third-party plugins and scenes keep working; upstream merges.
- Break free and modify libobs. Rejected: plugins break, merges become impossible over time.

How Studio gets inside (the owner asked for "whichever runs cleanest with full functionality")
- **1. OBS's Qt window + Studio's existing background code running windowless (chosen).** Full Studio functionality on
  day one (the code is reused, not rewritten); Electron's browser is removed; our changes live in plugins plus a few
  marked interface hooks, so upstream merges stay clean; a crash in Studio's code cannot stop the stream.
- 3. Rewrite Studio natively in C++/Qt. Leanest in theory, but many months of rewriting ~60 working modules, new bugs
  everywhere, harder merges. Kept as an option per module only where measurement shows a real gain.
- Dropped: rebuild the whole interface as a web app on libobs (the Streamlabs Desktop architecture). Breaks plugin docks
  and upstream interface merges; heavier.

## 5. Architecture overview

```
certifried-studio.exe  (OBS frontend + libobs, rebranded)          ← the only window
 ├─ plugin: certifried-bridge   (C++)  supervises helpers, Studio docks, mic tap, sounds, dialogs, tray items
 ├─ plugin: performance-guard   (C++)  first-run tiering, live monitoring, fixes
 ├─ plugin: veyra-source        (C++)  optional; shows Veyra's output via a shared GPU texture
 ├─ obs-websocket (bundled, 127.0.0.1 only, app-generated password)
 ├─ child: studio-engine  (bundled Node.js, no window) = today's Studio src/main modules
 │     └─ its existing helpers: whisper-server.exe, heart-ble-helper.exe, govee-ble-helper.exe …
 └─ child: veyra-engine   (optional, no window) = Veyra fork in a headless mode
```

Children run in a Windows job object so they end with the app; the bridge restarts a crashed child with backoff and
shows a non-blocking notice. The stream/recording never depends on a child being alive.

## 6. Components

### 6.1 Repository and fork layout
- New public GitHub repository forked from obsproject/obs-studio (name left to the builder; must not contain "OBS").
- `upstream` = OBS release tags only. Our work lives in a single top-level folder (e.g. `certifried/`: plugins, engine
  packaging, branding, installer, CI) plus a short, documented list of patches to existing OBS files (branding strings,
  icons, config-folder name, updater endpoint, a first-run hook). Each patch is small and listed in `certifried/PATCHES.md`
  so a merge conflict is easy to locate.
- Studio's engine source stays in the CertiFriedUtility repo (desktop/studio) and is pulled in as a pinned build
  artifact or submodule (builder's choice), so the Electron Studio and the engine share one source while both exist.

### 6.2 App shell (patched OBS frontend)
- Rebrand: product name, executable, icons, About box (with OBS attribution as permitted and the NVIDIA marks once
  approved), installer.
- Own config root, so stock OBS settings are untouched. It must **not** be `%APPDATA%\CertiFried Studio` (Electron
  Studio's folder, section 3); the builder picks a distinct name.
- First-run wizard step (via hook) offers: import scene collections, profiles and plugin list from `%APPDATA%\obs-studio`
  (copy, never move), import today's Electron Studio settings, run the performance guard's tiering.
- OBS's own auto-updater points at our update feed (6.7) or is replaced by ours.

### 6.3 certifried-bridge plugin
- **Supervision:** start/stop/restart studio-engine and veyra-engine; pass them a per-launch random token and ports.
- **Studio docks:** creates browser docks (OBS's built-in CEF via `obs_browser_init_panel`) for each Studio screen,
  plus chat and activity feed, loading pages from studio-engine on 127.0.0.1 with the token. Docks behave like any OBS dock
  (dockable, saved in the layout).
- **`window.studio` shim:** Studio's renderer talks to its main process only through `window.studio.call(channel, payload)`
  (≈130 named calls, one generic `ipcMain.handle` loop at main.js ~line 1320) and `window.studio.on(push)` (7 pushes:
  state, activity, pair-code, voice-level, voice-log, heart, input-seen). The docks get a small script providing the same
  `window.studio` object over an authenticated local WebSocket to studio-engine, so the renderer code (index.html, app.js,
  extras.js, tools.js) runs unchanged.
- **Mic tap for voice commands:** today a hidden Electron window captures the mic (getUserMedia + AudioWorklet → 16 kHz
  16-bit mono → `voice:pcm`). The bridge instead taps the chosen OBS audio source with
  `obs_source_add_audio_capture_callback`, converts to 16 kHz mono PCM16 and streams it to studio-engine. Default source =
  the user's mic source in OBS.
- **Sound playback:** today the hidden audio window plays Studio's sounds (`audio:started/ended/error/reply`) to one
  chosen output device. The bridge (or engine) plays them natively to that Windows device instead; see section 8.
- **Native services Studio's main.js took from Electron:** dialogs (`files:pick`, prompt windows) → Qt dialogs; open
  external links/folders, clipboard → bridge calls; tray menu items → added to the app's tray menu; global hotkeys →
  studio-engine keeps using uiohook-napi (already a dependency) or OBS hotkeys (builder's choice).

### 6.4 studio-engine
- Today's `desktop/studio/src/main` modules on a **bundled portable Node.js LTS**, no Electron. Only `main.js` imports
  Electron (app, BrowserWindow, Tray, Menu, ipcMain, safeStorage, globalShortcut, shell, nativeImage, session, dialog,
  clipboard); a new entry point replaces those uses as listed in 6.3, and serves the renderer files over HTTP on 127.0.0.1.
- Native modules (koffi, node-hid, onnxruntime-node, uiohook-napi) are N-API; builder verifies Windows x64 prebuilds for
  the bundled Node version.
- **Secrets:** Electron `safeStorage` is replaced by Windows DPAPI (via koffi). One-time migration reads the existing
  safeStorage-encrypted values (Electron/Chromium os_crypt key in Studio's "Local State") and re-saves them with DPAPI; if
  that is not possible the user re-enters them once, with a clear prompt.
- Connects to the app through the bundled obs-websocket on 127.0.0.1 with the app-generated password, so Studio's OBS
  modules (obs.js, obs-actions.js, obs-sources.js, vod-safe.js, privacy-guard.js …) keep working unchanged.
- Keeps its existing helper executables and the server connection (pairing, automations, voice commands) as today.

### 6.5 Veyra (optional)
- Built from the owner's Veyra fork (branch `certifried`), as a separate GPL-3.0 program with a new **headless mode**:
  no window, controlled by the bridge (start/stop, pick capture device, quality presets), all its own settings kept.
- Output reaches the app through a new **veyra-source** plugin: Veyra renders in D3D12, the app in D3D11, so frames are
  shared as a cross-API shared texture (no CPU copy, no virtual camera). The Veyra window and virtual camera remain
  available for anyone who wants them.
- Off by default. Offered only when the GPU supports at least one shippable path (NVIDIA RTX official runtimes, AMD
  FidelityFX, Intel XeSS) and the performance guard says the PC has headroom.
- Ships only the runtimes allowed in section 3; the experimental/community runtimes are excluded from this build.

### 6.6 performance-guard plugin
- **First run (tiering):** detects GPU vendor/model and VRAM, CPU cores, RAM, and which hardware encoders work (NVENC,
  AMF, QSV); sets encoder (hardware first, x264 only as last resort), canvas/output resolution, fps, scaling filter and
  bitrate from a tier table; explains each choice in plain words; never overwrites an imported profile without asking.
- **Live monitoring:** reads libobs stats (frames missed due to rendering lag, skipped due to encoding lag, dropped
  network frames, audio buffering/underruns, average frame render time) plus GPU utilisation/temperature where available
  and number/activity of browser sources.
- **Fixes:** a status panel and clear notices ("your game is using the whole GPU: …", "encoder overloaded: switch to …"),
  one-click fixes, and an opt-in auto mode that steps quality down in safe, reversible steps. Suggests merging multiple
  browser overlays into one (Studio already has a combined "CertiFried Canvas" overlay).
- Watches for the conditions that precede freezes/black screens (sustained GPU saturation, VRAM exhaustion, rising GPU
  temperature) and warns before they happen; it cannot prevent a driver crash, and says so honestly.

### 6.7 Builds, upstream sync and updates
- **CI:** GitHub Actions on the public repo (free), Windows runner, same toolchain OBS uses for its Windows builds.
- **Upstream watcher (scheduled):** when OBS publishes a new release tag, or the Veyra upstream publishes a release:
  1. merge into a fresh branch; on any conflict → stop, open an issue/PR describing the conflicting files, ship nothing;
  2. build; run OBS's tests, our plugin tests, studio-engine's tests (`npm test`) and a smoke test (start the app,
     load sample scene collections, record ~10 s, read stats, start/stop the helpers);
  3. only if all pass, publish to the **beta** update channel (the owner's own install can follow beta).
  Promotion to **stable** happens only when the owner clicks "promote" (e.g. a manual workflow run).
- **Updates to users:** unsigned installers and an update feed on GitHub Releases; the app checks, downloads in the
  background and installs on quit (same behaviour users know from today's Studio). The same pipeline handles our own
  changes, not only upstream ones.

## 7. Delivery order

1. Fork, rebrand, own config root, CI build and the upstream watcher (no Studio yet): an OBS-equivalent app that updates.
2. Bridge + studio-engine: full Studio functionality inside the app (docks, shim, mic tap, sounds, secrets migration).
3. Performance guard.
4. First-run import and installer polish for other streamers (the owner's own import of their OBS + Studio settings is
   needed already in stages 1–2).
5. Veyra headless mode + veyra-source (largest technical risk: cross-API texture sharing; can slip without blocking 1–4).

## 8. Calls made after the builder review (designer's calls; the owner can overturn any)

- **Sounds keep today's behaviour:** played natively to the Windows output device the user picked (one global device +
  master volume, as in sound.js today), not added to the OBS mix, so VOD/track behaviour does not change. The saved
  browser device id is migrated by matching the device label. An "into OBS" option can come later.
- **Performance guard never interrupts a live stream or recording on its own.** While live it may only adjust bitrate
  (where the encoder supports it), hide/deactivate sources the user marked as optional, and warn. Fixes that need an
  output restart (canvas/output size, fps, encoder) are offered as one-click fixes for when the user is not live.
- **One Studio dock, not one per tab:** Studio's single page (14 tabs) becomes one dock. Chat, activity and controls are
  the existing CertiFried server web docks (obs-docks.js, dock key) added as built-in docks. Budget: total RAM of the app
  with Studio docks open must be below stock OBS + Electron Studio on the same PC (measured on the owner's PC before and
  after; numbers recorded).
- **Per-user install, no admin prompt, plus a portable build, as Studio today.** The virtual camera (needs admin to
  register) is an optional one-time elevated step offered when the user first turns it on.
- **Nothing leaves the PC by default.** No telemetry; Studio's "no install id" rule stays. OBS's crash/log upload, "What's
  New" and other obsproject.com calls are removed or pointed at nothing; the streaming-services list ships with the app and
  updates with it. Tier-table tuning uses the owner's own measurements and, later, an explicit opt-in "send my performance
  report" to the CertiFried server only.
- **Game capture in anti-cheat games:** ship OBS's own signed game-capture hook, inject helper and virtual-camera binaries
  from the matching official release unmodified (GPL; source is the tagged OBS release), instead of rebuilding unsigned
  copies, so anti-cheat titles keep accepting the hook. The builder verifies this per release in the smoke test.
- **Studio's "Set up OBS" modules** (obs-docks.js, obs-setup.js, obs-config.js) are hardwired to `%APPDATA%\obs-studio` and
  obs64.exe; inside the app they point at the app's own config and are hidden where they make no sense (e.g. "install
  docks into OBS").
- OBS's browser (obs-browser) and obs-websocket are git submodules: the fork's CI checks out with submodules.

## 9. Left to the builder / open items

Left to the builder: repository name; IPC/WebSocket message format and port handling; how the engine source is pulled
in; installer technology; hotkey mechanism; tier-table thresholds (initial values, tuned later from real stats); test
frameworks; how the smoke test gets a GPU on CI (e.g. WARP software rendering) within the no-cost rule.

Owner decisions from the review round are recorded in section 3 (coexistence, signing, audience/promotion).
Still open for later (does not block planning): the date Electron Studio is retired; whether to notify NVIDIA and request
approval of the NVIDIA marks before stage 5 ships to the public; whether to let two or three of the streamers who asked for
this try a beta before the public release (the owner's current rule is owner-only until all stages are done).

## 10. Final additions (2026-12-10, designer; facts checked against the OBS master source zip)

**10.1 Keep OBS's GPU priority (biggest single risk found).** On NVIDIA/AMD GPUs, official OBS raises its own GPU
scheduling priority so a game cannot starve the stream (`libobs-d3d11/d3d11-subsystem.cpp`, `set_priority`, called at
device start-up; it logs "failed (not admin?)" when not elevated). The feature is compiled in only when
`GPU_PRIORITY_VAL` is set, and OBS's CI takes that value from a **private repository secret**
(`.github/workflows/build-project.yaml`: `GPU_PRIORITY_VAL: ${{ secrets.GPU_PRIORITY_VAL }}`). A fork built from source
therefore loses it silently: more "frames missed due to rendering lag" in GPU-heavy games, which is the main symptom
users report. Rule: ship the **official, unmodified `libobs-d3d11.dll` from the matching OBS release** (the same approach
as the game-capture hook binaries, section 8) instead of our own build of it, so the official value is kept. We do not
guess or copy the secret value. The smoke test checks the log for "D3D11 GPU priority setup success" when the app runs
elevated. Libobs keeps its file name `obs.dll` (third-party plugins link against it too). The performance guard explains
the trade-off plainly: per-user install does not elevate, and on a PC that drops frames while gaming it offers "start
elevated" (a normal UAC prompt each time) or an optional per-machine install into Program Files. It never sets up a
silent no-prompt elevated launch (scheduled task or similar) of a per-user install: that folder is writable by any program
the user runs, so it would hand admin rights to anything that replaced the exe.

**10.2 What "removing bloat" really means here.** Measured on the owner's PC: OBS's browser module (CEF) is 399 MB on
disk and all other OBS modules together about 35 MB. Idle modules cost almost no CPU/GPU, so deleting first-party modules
gains little and breaks scene collections that use them. The real gains are:
- Electron gone (873 MB RAM, 7 processes today, section 2).
- **Lean defaults:** hardware encoder; browser sources with frame rate capped and "shutdown when not visible"; the
  combined CertiFried Canvas overlay instead of many browser sources; no preview scaling surprises; replay buffer off by
  default.
- **Optional modules, not deleted modules:** OBS master already has a Plugin Manager that disables modules by name
  (`frontend/plugin-manager`, `obs_add_disabled_module`). The installer and first-run tiering preset rarely used
  first-party modules off on low tiers (e.g. DeckLink, AJA, VST, WHIP/WebRTC, scripting: builder confirms the final list
  from real module usage), and the user can turn any back on. Scene collections referring to a disabled module show a
  clear "turn module X back on" notice instead of silently missing sources.

**10.3 Crash-safe recordings by default.** OBS master already defaults new profiles to hybrid MP4
(`DEFAULT_CONTAINER "hybrid_mp4"` in `frontend/widgets/OBSBasic.cpp`), which survives a crash, black screen or forced
restart. Keep that default, and when importing an old profile that records to plain MP4, offer to switch (never switch
silently). OBS's **safe mode** after a crash (launch without third-party plugins, scripts and websocket) is kept and
explained in plain words, since a bad third-party plugin is a common cause of freezes.

**10.4 Third-party plugins.** OBS loads third-party plugins from `C:\ProgramData\obs-studio\plugins\<plugin>` (and legacy
paths) (`frontend/plugin-manager/PluginModuleLoader_Windows.cpp`). Plugin installers made for OBS put them there, so the
app picks them up as well as stock OBS. That is intended (compatibility), but a plugin built for a different OBS version
can crash either app: the app shows each third-party plugin's declared OBS version, and the performance guard flags
plugins that appear in crash logs. Plugins installed into stock OBS's own program folder are offered for import (copy).

**10.5 Local security of the Studio engine.** studio-engine's HTTP/WebSocket server binds to 127.0.0.1 only, requires the
per-launch token on every request and connection, and rejects requests whose Host/Origin is not its own 127.0.0.1 address,
so a web page in any browser on the PC cannot drive Studio through DNS rebinding or cross-site requests. The token is never
written to logs. Same rules for obs-websocket: 127.0.0.1 only, app-generated password.

**10.6 Diagnostics instead of log upload.** OBS's log/crash upload to obsproject.com is removed (section 8), so the app adds
**"Create diagnostics file"**: a local zip of recent OBS and Studio logs, the performance guard's stats, GPU/driver/Windows
version and module list, with secrets, tokens, stream keys and the privacy-guard words removed. The user decides whether to
send it to anyone.

**10.7 Rollback and backups.** Before any update installs, the app keeps the previous version and offers "roll back to
previous version" in one click. Before any import, migration (secrets, config) or first run of a new version that changes
settings, the config folder is copied to a dated backup (last 5 kept). Uninstall never touches stock OBS or Electron
Studio, and keeps the user's settings unless the user ticks "remove my settings".

**10.8 How we know it worked (measured, not assumed).** Before stage 1, record a baseline on the owner's PC with stock OBS
33 + Electron Studio, with the owner's real scene collection and the same game, settings and duration: total RAM and CPU
of all processes, OBS's missed/skipped/dropped frame counts, average render time, and audio buffering. Each stage repeats
the same measurement. A stage is done only if: no new missed/skipped frames versus the baseline, RAM below the baseline from
stage 2 on, everything Studio does today still works (checklist taken from the Studio tabs and voice commands), and the
smoke test passes on CI. Numbers are recorded in the repository.

**10.9 Windows checks in the performance guard (advice only).** Reads, and never changes on its own: Hardware-accelerated
GPU scheduling (OBS already logs a warning when it is on), Game Mode, power plan, Xbox Game Bar background recording, free
disk space on the recording drive, and the GPU driver version. Each finding comes with a plain explanation and a link to the
Windows setting.
