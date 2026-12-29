# CertiFried Studio user guide

CertiFried Studio is one app for streaming and recording, with CertiFried Studio's tools built in: the Studio dock, voice commands, sounds, a performance check and safe updates. This guide covers what you need day to day.

Contents:

1. [Install](#install)
2. [The first run](#the-first-run)
3. [The Studio dock](#the-studio-dock)
4. [Your Twitch account](#your-twitch-account)
5. [Voice commands: choosing the microphone](#voice-commands-choosing-the-microphone)
6. [Sounds](#sounds)
7. [The Performance dock](#the-performance-dock)
8. [Diagnostics file](#diagnostics-file)
9. [Updates and rolling back](#updates-and-rolling-back)
10. [The Veyra source](#the-veyra-source)
11. [CertiFried Studio for your own OBS](#certifried-studio-for-your-own-obs)
12. [Uninstall](#uninstall)
13. [Where things are kept](#where-things-are-kept)

## Install

Download `CertiFried-Studio-<version>-Setup.exe` from the [releases page](https://github.com/xXDeath420Xx/certifried-studio-app/releases) and run it.

**Windows may show "Windows protected your PC".** Click **More info**, then **Run anyway**. CertiFried Studio is free and not code-signed, so Windows does not know it yet. Setup's first page says the same.

What Setup asks:

- **Copy my OBS Studio settings.** If OBS Studio is on this PC, Setup can copy its scenes, profiles, plugin settings and scripts into CertiFried Studio. They are copied, never moved: OBS Studio itself is not changed and keeps working as before. This box is ticked on a first install and unticked when you install again.
- **Register the virtual camera.** Only if you need CertiFried Studio's virtual camera. Windows asks for administrator rights. If a virtual camera is already registered on this PC (for example by OBS Studio), the box is greyed out because it is not needed.
- **Who to install for.** By default Setup installs for you only, with no administrator prompt, into `%LOCALAPPDATA%\Programs\CertiFried Studio App`. You can also choose to install for all users (into Program Files); Windows then asks for administrator rights. Your settings stay your own either way.

If Setup says the Microsoft Visual C++ Redistributable is missing, install it from the link Setup shows. Setup carries on either way, but the app may not start without it.

After Setup, start the app from the Start menu: **CertiFried Studio App** > **CertiFried Studio App**.

This app and CertiFried Studio for your own OBS (the smaller app that runs next to OBS Studio) never run at the same time. If that app is running, this one says so and does not start: quit it from its tray icon (right-click it, then **Quit**) and start this one again. Both use the same pairing, so you do not need to pair again.

### Portable copy

Each release also has `CertiFried-Studio-<version>-Portable.zip`. It has the same Studio engine and performance guard as the installed app. Unzip it into a folder you can write to (not Program Files) and run `bin\64bit\certifried-studio.exe`. A portable copy keeps all of its settings in the `config` folder inside that folder, and changes nothing else on the PC. A portable copy checks for updates and tells you when a newer version is out (**Tools > CertiFried updates…** shows it too), but it never installs anything: to move to a newer portable copy, download its `Portable.zip` from the releases page, unzip it into a new folder and copy your `config` folder across. It has no rollback either; keep the older folder if you may want to go back.

## The first run

The first time CertiFried Studio starts, a short setup opens (**Welcome to CertiFried Studio**). You can run it again at any time from **Tools > CertiFried Studio > Run the first-run wizard again…**.

1. **Bring over your OBS Studio setup.** Copies your OBS Studio scenes, profiles, plugin settings and scripts, and offers to copy the plugins you added to OBS Studio. Nothing is moved: OBS Studio is not changed. If Setup already copied your settings, this page says so.
2. **Bring over CertiFried Studio.** Shows what was brought over from CertiFried Studio for your own OBS (your Studio settings and pairing).
3. **Best settings for this PC.** The performance check suggests settings for your graphics card and encoder. Choose **Apply these settings** to use them, or **Skip (keep the current settings)**. Skip is the default, so nothing changes unless you choose Apply.
4. **Recordings.** If your profile records to plain MP4, the app offers **Record to hybrid MP4 (recommended)**. A plain MP4 file cannot be opened after a crash or a forced restart; a hybrid MP4 file can, and it plays everywhere MP4 does. **Keep plain MP4** leaves it as it is.

When you click **Finish**, the app first backs up its settings folder. Then it closes and opens again by itself to bring your settings in. When it is back, a short summary shows what was done.

## The Studio dock

The **CertiFried Studio** dock is Studio, inside the app: status, activity, sounds, hotkeys, triggers, voice, lights, heart rate, audio, apps, games, tools and settings, as in CertiFried Studio for your own OBS. The first time, it opens as a floating window over the main window. Drag it where you like; after that it stays where you put it. If you closed it, open it again from the **Docks** menu.

While Studio starts or restarts, the dock shows a short message such as "Studio is starting…". Your stream and recording keep going while Studio restarts; you do not need to do anything.

Your CertiFried chat, activity and controls docks come from the server. They keep the places of the docks they replace, so your layout stays as it was. If one shows **Set up CertiFried docks** or **Reconnect docks**, click it to connect it again.

Other devices can't control the app through OBS's websocket unless you allow it: **Tools > CertiFried Studio > Allow other devices to control the app (websocket)**. It takes effect after you restart the app.

## Your Twitch account

Sign in to Twitch once and the app fills in your stream key and adds Twitch's **Chat**, **Activity Feed**, **Stream Information** and **Stats** docks, as OBS does.

1. Open **Settings > Stream**. Choose **Twitch** as the service.
2. Click **Connect Account**. A sign-in window opens on Twitch's own page.
3. Sign in to Twitch and approve **CertiFried**. It asks only to read your stream key. The window closes by itself.

The sign-in goes through CertiFried's server (certifriedmultitool.com) instead of OBS's, because OBS's sign-in only works in OBS itself. Nothing is sent until you click **Connect Account**. If you signed in to Twitch in OBS before, sign in once more here: that sign-in belonged to OBS and does not carry over. To sign out, click **Disconnect Account** in the same place.

## Voice commands: choosing the microphone

Voice commands listen to one of your audio sources in the app. Choose it in the Studio dock: **Voice** tab > **Microphone**. The list shows your audio sources, microphones first. If you do not choose one, Studio uses your **Mic/Aux** source, or else your first microphone.

- Voice commands hear the microphone even when it is muted in the mixer, so you can mute yourself on stream and still give commands.
- If you rename or remove the chosen source, voice commands stop and Studio says the microphone is off. They start again by themselves when a source with that name is back.
- If no sound at all comes from the microphone for 3 seconds (for example, it was unplugged), Studio says the microphone was lost.

## Sounds

Studio's sounds (alerts, hotkey sounds and voice command feedback) are played by the app itself. Choose where they play in the Studio dock: **Sounds** tab > **Output device**. **Windows default** follows Windows' own choice.

If the chosen device is unplugged or stops working while a sound plays, the sound carries on through Windows' default device, and the next sounds play there too until your device is back.

## The Performance dock

The **Performance** dock watches the stream and the PC while you use the app:

- A coloured status line: green when all is well, amber when something may hold the stream back, red when something needs attention now. It says "Frames are being lost" only when frames really are (late frames, a skipping encoder or dropped network frames). A graphics card that warms up when a game starts is normal and is not reported; it is reported when it gets close to its limit and keeps climbing, and as red once it reaches the limit.
- What is wrong, in plain words, and a button for each fix that can help. A fix that needs the stream or recording stopped says "Available after you stop." while you are live.
- Windows checks (hardware-accelerated GPU scheduling, Game Mode, Game Bar, power and Storage Sense), each with a button that opens the right Windows settings page. The app never changes Windows settings itself.
- A line about the PC and its live numbers.

If frames are late because a game takes the graphics card, the dock may offer **Graphics priority** with **Restart elevated**: the app closes and starts again as administrator, which lets it raise its graphics priority. Windows asks you each time.

The **Tools > Performance guard** menu has:

- **Auto-fix while live**: while you are live it does only two things by itself: it lowers the stream bitrate and hides the sources you marked "Optional when the PC is struggling", one step every 30 seconds while a problem lasts, and undoes them after 5 minutes without problems. It never changes your browser overlays or your video settings; those fixes stay buttons you press yourself. It is off until you turn it on.
- **Third-party plugins...**: the plugins that did not come with the app, and any that were named in a recent crash.

**A scene uses a plugin you turned off.** If you turned a plugin off in **Tools > Plugin Manager** and a scene uses it, the app tells you when the scene collection loads, for example: "Scene 'Gaming' uses Move Transition, which is turned off. Turn it back on in Tools → Plugin Manager." Nothing is turned on or off for you.

Notices from the performance check appear as Windows notifications from the app's tray icon (or, without a tray icon, as a small note in the corner of the main window). They never take focus from your game.

## Diagnostics file

If something goes wrong and someone asks for details, use **Help > Create diagnostics file...**. It makes a zip on your Desktop with recent app and Studio logs, the performance check's numbers, the list of loaded plugins, and your graphics card, driver and Windows version. Passwords, stream keys, tokens and your private words are removed first. Nothing is sent anywhere: you decide whether to send the file to anyone.

## Updates and rolling back

Open **Tools > CertiFried updates…**.

- **Update channel:** **Stable** (the default) or **Beta (early builds)**.
- The app checks for updates every 6 hours, or when you click **Check now**. A new version downloads in the background and is checked against its published checksum. It installs when you close the app, and the app opens again by itself. While it installs, a small **Updating CertiFried Studio** window shows the progress. If you open the app during that time, it closes again straight away so the update is not interrupted; wait for it to open by itself. If an update stops part-way, the app is left as it was before the update, Veyra included.
- Before every update, Setup backs up your settings folder (the newest 5 update and first-run backups are kept). A backup made before a one-time change, such as `...-before-studio-import` or `...-before-veyra-source`, is never deleted by the app or Setup; delete it yourself when you no longer need it. If the backup fails, the update stops and nothing changes; the app tells you at the next start.
- An update never closes your other programs. If another program (Discord, a browser) is using the app's virtual camera while the update runs, Setup keeps the camera file that is in use and replaces it at a later update.

**Rolling back.** The app keeps the installers of the last few versions you installed (the newest 3). If an update causes trouble, click **Roll back to <version>** in the same window. The kept installer is checked first; the rollback then runs when you close the app, and the app opens again on the earlier version. After a rollback, the version you rolled back from (and anything older) is not offered again; the next newer version is. Rollback is only offered to versions that can back up your settings safely, so very early betas are not offered. If there is nothing to roll back to, the window says why.

## The Veyra source

The Veyra source shows the picture from your own Veyra install directly in a scene, without the virtual camera in between. Veyra runs without its window, inside the app; it uses the Veyra install you already have, with its capture device, effects and presets. It is optional: nothing about Veyra runs until you add the source.

**Adding it.** In a scene, click **+** and choose **Veyra (enhanced capture)**. When the source is shown (in the program, the preview or a projector), the app starts Veyra and its capture; you see Veyra's enhanced picture at the size Veyra makes it (for example 2560x1440). When the source is hidden, the capture stops 10 seconds later, and Veyra itself closes after 5 minutes unused, so showing it again is quick.

**Its settings** (right-click the source, **Properties**):

- **Capture device** and **Quality preset**: the devices and presets from your Veyra install. They fill in once Veyra runs. Leave them on **The device Veyra used last** and **Veyra's current effects** to use what you set in Veyra's own window. Changes are saved in Veyra's settings, so its window sees them too.
- **Keep Veyra running when hidden**: off by default. Turn it on to have Veyra ready for the next scene that shows it. With the last setting here on, this counts only while you are live, recording, or using the replay buffer or the virtual camera.
- **Stop Veyra after it is hidden for**: the 10 seconds above, if you want another delay.
- **Rest while nothing is live, recorded or on screen**: on by default. A minute after you minimise the app, send it to the tray or your monitors turn off, Veyra stops, and soon after it closes and gives the graphics memory back. Going live, recording, the replay buffer, the virtual camera or opening the app's window starts it again by itself. The sound it plays from your capture device stops too while it rests; turn this off if you listen to a console through it with the app minimised.

**More than one Veyra source** (for example one in each scene) share the same capture. Switching between them never stops or restarts it, and Veyra stops only when none of them is shown, kept running or within its delay. If they ask for different capture devices or presets, the one shown first decides, and the others show the same picture until it is hidden; their properties say so.

**Where Veyra is installed.** The app finds your Veyra install by itself (Veyra's installer, its "start when you sign in" setting, or the Veyra window while it is open). If it does not (for example a portable copy that was never open while the app ran), choose its folder in **Tools > CertiFried Studio > Veyra folder…**, the folder that holds `Veyra.exe`. The folder is a setting of the app, not of the source, so a scene collection you import can never change where Veyra runs from. A Veyra copy in a temporary or Downloads folder is not used.

**When it cannot show a picture**, the source shows a dark frame with the reason in plain words, and the stream and recording carry on:

- **Install Veyra to use this**: no Veyra install was found. The source's properties link to the official Veyra releases page.
- **Veyra's window is open. Close it to use Veyra inside CertiFried Studio.**: the Veyra window holds the capture device. Close it, and the source starts by itself.
- **Veyra is using a different graphics card than CertiFried Studio**: both must render on the same graphics card. Set the same card for both in **Windows Settings > System > Display > Graphics**.
- **Veyra stopped**, or Veyra's own reason (for example a capture device that is unplugged). If Veyra stops unexpectedly, the app starts it again by itself and tells you only if that keeps happening.

The source type is always in the list, but its properties say **Not available on this PC** when there is no Veyra install, or when your graphics card has no supported path (an NVIDIA RTX card with Veyra's NVIDIA runtimes, or an AMD or Intel card with FidelityFX or XeSS). When the Performance dock sees the graphics card already working at its limit, the properties warn that Veyra may cause dropped frames.

**Sound.** The source shows the picture only. Veyra plays its capture device's sound itself, like its window does; route it in Windows' per-app sound settings (it appears as `veyra-headless.exe`).

## CertiFried Studio for your own OBS

CertiFried Studio also comes as a smaller app that runs next to OBS Studio instead of having it built in. Both apps are kept up to date, and both are on the [download page](https://certifriedmultitool.com/downloads/studio). This app does everything that one does, and at its first start it brings over that app's Studio settings and pairing. Keep both installed for as long as you like; they never run at the same time.

If both are installed, once you are on a stable (non-beta) version **Tools > CertiFried updates…** asks once: **Remove the other CertiFried Studio app?**

- **Remove** runs that app's own uninstaller in the background. Quit it from its tray icon first; if it is running, this app tells you and removes nothing. Its settings folder stays, and you can install it again from the download page at any time.
- **Keep** leaves it installed.

Either way, you are not asked again. You can still remove it later in **Windows Settings > Apps > Installed apps**, where it is listed as **CertiFried Studio** followed by its version.

## Uninstall

Uninstall the app from **Windows Settings > Apps > Installed apps** (it is listed as **CertiFried Studio App**), or from the Start menu: **CertiFried Studio App** > **Uninstall CertiFried Studio App**.

The uninstaller asks whether to **Remove my settings**. The box is not ticked, so your settings stay unless you tick it: install again later and everything is as you left it. If you tick it, the uninstaller deletes your CertiFried Studio settings folder (`%APPDATA%\certifried-studio-app`, with its backups) and nothing else.

Either way, the uninstaller never changes OBS Studio or its settings, and never changes CertiFried Studio for your own OBS or its settings.

## Where things are kept

| What | Where |
|------|-------|
| The app (installed for you) | `%LOCALAPPDATA%\Programs\CertiFried Studio App` |
| The app (installed for all users) | `C:\Program Files\CertiFried Studio App` |
| Your settings | `%APPDATA%\certifried-studio-app` |
| Settings backups (newest 5 update backups, plus any one-time backups) | `%APPDATA%\certifried-studio-app\backups` |
| A portable copy's settings | the `config` folder inside the portable folder |
| Diagnostics files | your Desktop |

The app sends nothing about you anywhere: no analytics, no telemetry and no install id.
