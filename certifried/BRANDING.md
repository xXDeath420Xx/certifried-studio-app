# Branding

## Product strings

| What | Value |
|------|-------|
| Product name | CertiFried Studio |
| Company name (version info) | CertiFried |
| Executable | `certifried-studio.exe` |
| Config folder | `%APPDATA%\certifried-studio-app` (never `%APPDATA%\CertiFried Studio`, which is Electron Studio's) |
| Website | https://github.com/xXDeath420Xx/certifried-studio-app |
| Description | Free streaming and recording app |
| Copyright | (C) Lain Bailey and OBS contributors; (C) CertiFried contributors |
| Window title | `CertiFried Studio <version> - Profile: … - Scenes: …` (Studio Mode adds `(Studio Mode)` after the name) |
| Tray tooltip and notification title | CertiFried Studio |
| About box | Name "CertiFried Studio"; text "CertiFried Studio is a free streaming and recording app. Built on open-source software. See the licence link below." |
| Icons | `certifried/branding/app.ico` (copied unchanged from Electron Studio's `desktop/studio/build/icon.ico`, 16–256 px) and 256x256 PNGs rendered from its 256 px frame: `app-256.png`, `tray-active-256.png` (red dot, as upstream), `tray-paused-256.png` (yellow pause bars, as upstream) |

All of these are applied at build time by `certifried/build/rebrand.mjs`. See `PATCHES.md` for the rule list.

## OBS trademark guidance check (Task 4, 2026-12-10)

**Result: no published wording allows a fork to say "built on OBS Studio", so the About box uses the fallback wording.**

What I looked for: a trademark or brand-usage policy from the OBS Project that covers forks or modified builds, and any attribution wording it allows.

What I found:

- `https://obsproject.com/trademark` returns HTTP 404 (checked 2026-12-10). I found no other trademark or brand policy page on obsproject.com.
- The only published OBS Project policy on use of the name and logo is the **"Forum Resource and IP Policy"**. It was posted by Fenrir (Forum Admin) on 2024-08-08, and its most recent update is dated 2026-07-29. I read it on 2026-12-10 at:
  - https://obsproject.com/forum/threads/forum-resource-and-ip-policy.178569/
  - https://obsproject.com/forum/threads/forum-resource-and-ip-policy.195980/ (current copy)
- The policy says it applies to "ANY application, tool, or plugin you create, not only ones submitted to the Resources system". Quotes from it:
  - "Do not suggest an official partnership or affiliation with OBS or the OBS Project"
  - "It should be clear to users that your app or plugin is not part of OBS or developed by the OBS Project."
  - "Do not use the letters "OBS" to identify the resource"
  - "Do not use the OBS logo or IP without authorization"
  - "You are not permitted to use the OBS name or logo in your application or plugins branding"
  - "In certain cases, we permit the usage of the words "for OBS" but this is on a case by case basis and at our discretion."
- The policy has **no** wording about "based on" or "built on" OBS Studio, and no attribution wording for forks. The only fork rule is about using `obs-` in repository names, which this repository does not do.
- For background only, not policy: in February 2025 the OBS Project demanded that Fedora remove the OBS name and logo from its unofficial Flatpak build (reported by gamingonlinux.com, itsfoss.com and heise.de).

**Decision:** "Built on OBS Studio" is not clearly allowed, so the About box says "Built on open-source software. See the licence link below." This is the plan's fallback wording, changed by a controller ruling on 2026-12-10 to point at the License link that the About box actually has (OBS has no Help → Licences menu item).

The product name, executable, icons, window title, tray tooltip and version info carry no OBS name or logo. The following still mention OBS, and none of them is branding:

- The copyright line names Lain Bailey and OBS contributors. GPL notices must be kept.
- The licence text and the AUTHORS file are shown unchanged from the About box.
- The "already running" dialog names "OBS Studio" as the other program that may be running. The single-instance mutex `OBSStudioCore` is shared with stock OBS, so the message is factual.
- The About box keeps upstream's "Make a Contribution" and "Get Involved" links to obsproject.com under the heading "Support open-source software".

The other roughly 50 "OBS" strings in `en-US.ini` are reviewed in stage 4.

## Installer and user guide (Task 4.3, 2026-12-13)

The installer's licence page shows the "Licence" section of `certifried/README.md`, then `COPYING`. Following the check above, it does **not** say "Built on OBS Studio": no published OBS Project wording allows that for a fork, so it is left out. What the licence page and the README do say about OBS is licence information and the non-affiliation statement the OBS Project's policy asks for ("It should be clear to users that your app or plugin is not part of OBS or developed by the OBS Project"):

- "The parts derived from OBS Studio are licensed under GPL-2.0-or-later." (a licence notice the GPL requires);
- "CertiFried Studio is not part of OBS Studio and is not made or endorsed by the OBS Project."

`certifried/docs/user-guide.md` names OBS Studio only as the other program on the PC (copying its settings, never changing it) and OBS's websocket by its function. None of this is branding: the product name, icons and installer branding stay free of the OBS name and logo.
