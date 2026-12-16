# "Computer, open the Studio" — design

Date: 2026-12-16. Status: draft for owner approval.

## Intent

The owner closes the CertiFried Studio App when they stop streaming. Voice control of the PC ("computer, …", Electron
Studio 0.2.31's PC commands, run by the engine inside the app) lives in the app, so closing it also ends PC voice
control. The owner wants a quick, hands-free way back: say "Computer, open the Studio" and the Studio comes up.

The owner chose **both** of these (2026-12-16):

- **A. Wake listener.** A tiny program, started at Windows sign-in, that listens only for the open phrase while the
  Studio is not running, and launches the app when it hears it.
- **B. Close to tray.** An option that makes closing the window hide the Studio in the tray instead of quitting, so
  voice PC control keeps working after a stream. The same phrase then brings the window back.

With both on, the phrase works whatever state the Studio is in: closed → the listener launches it; in the tray → the
app's own voice shows the window; already showing → the window is raised.

## Goals

- One phrase, "<lead word>, open the Studio" (lead word from the voice settings, default "computer"), opens the Studio
  from closed, from the tray, or from behind other windows.
- The listener costs next to nothing while the owner games: no Whisper, no GPU, ~1% of one CPU core or less.
- Everything stays on the PC: no audio stored, nothing sent anywhere, no telemetry.
- Closing the window can mean "hide in the tray" for people who want voice PC control between streams.

## Non-goals

- Any other command through the listener. It knows only the open phrase; every other "computer, …" command still
  needs the Studio running.
- Waking the PC from sleep, or opening the Studio before Windows sign-in.
- Changing what closing means for anyone who does not turn B on.

## Anti-goals (a failure even if it technically works)

- The listener opening the Studio from game audio, a stream, a video or a call (false wakes). One false open a day
  would make the owner turn it off.
- The listener and the Studio both hearing the phrase or fighting over the mic.
- A mic that is listened to without the owner being able to see that it is, or to turn it off in one click.
- The Studio hidden in the tray while still streaming or recording without the owner knowing.

## Constraints

- Owner rules: no telemetry; no cost-incurring changes; repos are public (no secrets); never test while live; nothing
  permanent changed during testing; never write `%APPDATA%\obs-studio` or `%APPDATA%\CertiFried Studio` from tests or
  from Claude (the app itself writing its own settings is normal); 127.0.0.1 never localhost; never bypass UAC.
- Both apps are maintained forever; neither is "old" or "new" in any wording.
- The app and Electron Studio never run at the same time (rule M01: mutexes `Local\CertiFriedStudio-App` and
  `Local\CertiFriedStudio-Electron`).
- The app's engine is Electron Studio's engine at a pinned LiveBot commit (`certifried/engine/studio-pin.json`); any
  voice-engine change is made in CertiFriedUtility `desktop/` (worktree + `deploy.sh land`), then re-pinned.
- Installer is Inno Setup (`certifried/installer/certifried-studio.iss`, `update-guard.iss`).

## Approaches considered

| | What | Trade-off | Chosen |
|---|---|---|---|
| A | Separate wake listener at sign-in, offline keyword spotter | New background program; mic listened to (locally) while Studio is closed | Yes |
| B | Close hides in tray; voice keeps running | Whole Studio (OBS, browser docks, Whisper) stays loaded after streams | Yes, as an option |
| C | Windows Voice Access ("open CertiFried Studio") | No code, but a second always-on command system that clashes with "computer, …" | No |
| D | Run Whisper all the time for the wake phrase | Far too heavy to leave running while gaming | No |

## Design

### A. Wake listener

**What it is.** `certifried-wake.exe`, a small native Windows program installed with the app, in its own folder
`bin\64bit\wake\` (with its DLLs, model and licence texts, so none of them sits next to `certifried-studio.exe`; it
opens `..\certifried-studio.exe`; ruling R17). It uses
sherpa-onnx keyword spotting (offline, Apache-2.0) with a small English keyword model (the ~3 MB zipformer
GigaSpeech KWS model), shipped in the installer. Mic audio is read in WASAPI shared mode, so other programs (Discord,
games, the Studio) are never blocked from the mic.

**When it listens.** Only while neither Studio is running, and no update of the app is being installed (Setup's
`Local\CertiFriedStudioApp-UpdateInstalling` counts as "a Studio runs"; ruling R17). It checks the two app mutexes
about every 2 seconds:

- Either mutex present → the mic is **closed** (not just ignored) and the tray icon is hidden.
- Neither present → the mic opens and the tray icon shows.

So the listener and the Studio can never both hear the phrase, and Electron Studio users who also installed the app
are never surprised by the app opening.

**The phrase.** Keywords: "<lead> open the studio", "<lead> open studio", "<lead> start the studio",
"<lead> launch the studio". The lead word is read (read-only) from the engine's settings file `voice.pc.leadWord` at
start and whenever the file changes; default "computer". The keyword threshold is tuned to favour misses over false
opens (anti-goal 1); a miss costs the owner one repeat.

**On a hit.** Launch the installed app (path from the install), then ignore further hits for 15 seconds. If the app's
mutex has not appeared within 30 seconds, or the launch itself fails (file missing, mid-update), the tray shows one
notification "Couldn't open CertiFried Studio" and the reason is written to the listener's log
(`%LOCALAPPDATA%\CertiFried Studio App\logs\wake.log`, no audio, no transcripts beyond "heard the open phrase").
The listener does not retry by itself. *(My call.)*

**Which mic.** The same mic the Studio's voice uses. In the app, voice reads an OBS audio source (`voice.inputDeviceId`
is an OBS source id or "communications" → OBS Mic/Aux, resolved by the bridge's mic rules,
`audio/mic-rules.cpp`), which the listener cannot resolve without OBS. So the **bridge writes the answer out**: whenever
the voice mic is chosen or the app starts, it takes that source's `wasapi_input_capture` `device_id` (a Windows
endpoint id, or "default") and saves it, with the device's friendly name, in the listener's own small file
`%LOCALAPPDATA%\CertiFried Studio App\wake.json` (written by the installed app only, never a portable copy; the
listener only reads it). OBS's "default" for a mic is Windows' default **communications** device (win-wasapi
`eCommunications`), so the bridge saves it as "communications" and the listener opens and follows that device (final
review, R17). Missing file, "default", or an endpoint that is unplugged → the Windows default recording device, and the
tray tooltip says which device it is using. (The owner's audio runs through Voicemeeter, so the default device alone may be the wrong one.)
*(Builder-check answer; the app's choice.)*

**Lead word → keywords.** The spotter needs keywords in the model's tokens. The listener encodes the phrases at start
with sherpa-onnx's own runtime keyword encoding (BPE vocabulary shipped with the model), so any lead word, including
multi-word ones, works without a fixed list. If a lead word can't be encoded, the listener falls back to "computer" and
the tray tooltip says so. The lead word comes from the engine settings (`voice.pc.leadWord` in the engine's
`settings.json` under the app's engine user-data folder, the same path the bridge gives the engine), read-only; a
missing, locked or unreadable file means "computer". The bridge also copies the current lead word into `wake.json`,
which the listener prefers, so it never has to read the engine's file at all. *(My call.)*

**Visibility and control.** While listening, a tray icon with the tooltip "Listening for 'computer, open the Studio'"
and a menu: "Open the Studio now", "Stop listening until next sign-in", "Turn off". "Turn off" sets the same setting as
the app's checkbox below.

**The setting.** In the app: Tools → CertiFried Studio → "Open the Studio by voice when it's closed" (checkbox).
Turning it on adds an HKCU Run entry for the listener and starts it; turning it off removes the entry and ends it.
**Off by default** for everyone (it opens a mic at sign-in); the owner turns it on once.

**Install, update, uninstall.** The listener is a build product of this repo, built by the same CI as the app, in
the installer's file set, and signed (or not) exactly as the app's own exes are today. The installer and the app's
updater end the listener (by its own named mutex `Local\CertiFriedStudio-Wake` plus a polite quit message, then by
image path under the install folder) before replacing files, alongside the existing `update-guard.iss` checks, and
start it again afterwards if the setting is on. Uninstall ends it and removes the Run entry. *(My call.)*

**Test hook.** `certifried-wake.exe --file <wav>` runs the spotter over a recording instead of the mic and prints
each hit, so the phrase, near-misses and game/stream audio can be tested from TTS and recordings without opening the
mic or launching anything (`--dry-run` prints what would be launched).

**Pass mark** *(my call)*:

- The open phrase is spoken by at least 3 TTS voices (Piper and Windows), 5 times each, clean and with game audio
  mixed under it. At least 90% of these must be caught.
- Near-misses must never fire: "computer, open Steam", "computer, open the downloads folder", "open the studio" with
  no lead word, and "the studio's open".
- An hour of game and stream audio must never fire. This is assembled from freely licensed clips plus TTS chat
  readouts, and kept out of the repo if its licence forbids including it.
- Last, a one-evening `--dry-run` trial on the owner's PC that only logs hits. It must log no false opens.

### B. Close to tray

**The setting.** In OBS's Settings → General → System Tray group, a new checkbox: "Closing the window keeps
CertiFried Studio running in the tray". **Off by default** (closing quits, as today); the owner turns it on.

**Behaviour when on.**

- Closing the main window while **not** streaming, recording or using the virtual camera hides it to the tray (the
  preview stops, as when OBS minimises to the tray). The engine, voice and docks keep running.
- Closing while streaming, recording or with the virtual camera on behaves exactly as today (OBS's usual exit
  confirmation), so the Studio is never silently live in the tray (anti-goal 4).
- The tray menu's "Exit" still quits for real. Windows shutdown and sign-out still quit normally.
- Turning the option on also turns on OBS's tray icon if it was off; without an icon there would be no way back.
- Hiding must leave the engine, Whisper and the mic tap running. This is an assumption the builder verifies first,
  before anything else is built on it: hide the app to the tray, then fire a PC command from a voice file. Bringing
  the window back is the bridge's existing `window.show`, which already brings the app out of the tray and turns the
  preview back on (`docks/studio-docks.cpp`).

### The in-app open phrase

A new PC command in the engine (CertiFriedUtility `desktop/studio/src/main/pc-commands.json`):
`studio.show`, safety "safe", patterns "open the studio", "open studio", "show the studio", "start the studio",
"launch the studio". It shows and raises the Studio's own main window: in the app through the bridge's existing
`window.show` host method; in Electron Studio by showing its main window. It must win over `app.open {app}` for these
phrases. Like other PC commands it needs the lead word; unlike them it is not paused while live (it only shows a
window). Shipped as Electron Studio 0.2.35 and re-pinned in the app.

## Release

- Engine change → CertiFriedUtility main via worktree + `deploy.sh land`; Electron Studio 0.2.35 to the feed
  (standing approval).
- App: re-pin the engine, add the listener, the setting and close-to-tray; publish an app beta (standing approval).
  Promotion to stable stays with the owner.
- Testing on the owner's PC only while not live; the listener tested first with `--file` recordings (TTS phrase,
  near-misses, a game/stream audio clip), then live mic with `--dry-run`, then for real.

## Left to the builder

- How the listener is built into the app's CMake/CI build and how sherpa-onnx is vendored.
- The exact keyword threshold (pick from the `--file` tests; favour misses).
- How the bridge/front end intercepts the main window's close for B (rebrand-rule patch vs. bridge event filter),
  following the existing patterns in `certifried/PATCHES.md`.
