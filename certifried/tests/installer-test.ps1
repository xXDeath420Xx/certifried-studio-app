<#
.SYNOPSIS
  End-to-end test of the CertiFried Studio per-user installer (Task 8).

.DESCRIPTION
  RUN THIS ONLY ON A DISPOSABLE RUNNER OR VM, NEVER ON THE OWNER'S PC.
  It writes a fixture into %APPDATA%\obs-studio, installs into the user profile,
  re-installs, and uninstalls. Without -Disposable it refuses to run unless GITHUB_ACTIONS
  is "true" and %APPDATA%\obs-studio does not exist yet. It always refuses (also with -Disposable) when
  %APPDATA%\CertiFried Studio or %LOCALAPPDATA%\Programs\CertiFried Studio exists: it writes a fake
  Electron Studio there.

  Steps and asserts:
    - creates %APPDATA%\obs-studio\basic\scenes\Fixture.json, a Scripts.json collection that
      loads scripts\fixture.lua from the obs-studio folder, global.ini, user.ini, scripts\fixture.lua and an
      obs-browser profile with a cache, and hashes every file under %APPDATA%\obs-studio; makes an
      Electron Studio settings folder (electron-studio-fixture.ps1: settings.json, Local State with a
      DPAPI-sealed key, secrets.json in Electron's v10 format, a sound) plus sentinels, and hashes it;
    - installs with /VERYSILENT /SUPPRESSMSGBOXES /TASKS=copyobs, with a test "CertiFried Studio wake" Run value (the
      wake listener's switch, wake-to-open Task 6b) written first;
    - asserts the wake listener is installed in its own folder (bin\64bit\wake\certifried-wake.exe,
      sherpa-onnx-c-api.dll, onnxruntime.dll, no onnxruntime_providers_shared.dll, and wake-model\ with exactly the int8
      encoder, decoder and joiner, tokens.txt and bpe.vocab, and wake-licenses\ with exactly the three pinned licence
      texts; none of them in bin\64bit next to certifried-studio.exe, ruling R17) and that Setup started it (the Run
      value was there), then closes it with WM_CLOSE. Fix round 1: Setup never starts the listener elevated, so the test
      reads its own token's elevation type first. With a Full (UAC-elevated) token, a Setup started from it must log
      that it does not start the listener; install 2 and the listener before it then run with this user's Limited token
      (a scheduled task, RunLevel Limited), so the start path is still checked. With a Default or Limited token, Setup
      starts it;
    - asserts the app and the copied settings exist, no .pdb or package bookkeeping was
      installed, updates\installed\<v>.exe exists, and installed.json records its SHA-256 (R23);
      scripts\ is copied and the copied Scripts.json points at it (R29 d), other script paths and
      non-ASCII text unchanged; the obs-browser cache is not copied;
    - starts the installed app the way a person would (Task 2.12): Studio's first start imports
      Electron Studio's settings into certifried-studio-app\studio\ (the import marker says done; the
      settings, both secrets, opened with DPAPI, and the sound are there), a backup
      <stamp>-before-studio-import exists, the Electron Studio folder is byte-identical; then closes
      the app's window and asserts it exits and no studio-engine process is left within 10 s;
    - adds Studio's downloaded voice files (studio\voice\models, studio\voice\cuda-*) and logs
      (ruling R12) before the next install;
    - edits the copied scene collection to {"name":"UserEdited"}, adds an obs-browser file whose
      path is over 260 characters and cache folders, re-runs the installer the way the updater
      did before R29 (no /TASKS, no /RELAUNCH), and asserts exactly 1 folder under backups\, that
      the backup holds the UserEdited state and the long path but no caches (R29 b), that the
      update did not re-copy OBS settings over it, that it has no studio\voice\models,
      studio\voice\cuda-* or studio\logs but the rest of studio\ (R12), and that the app was not
      started; with the wake listener running (and a ping.exe copy named certifried-wake.exe running outside the app
      folder), asserts Setup asked the listener to quit before its wait for the app folder's processes, did not have to
      end it, started it again (a new process), and left the outside one alone;
    - locks a file in the settings folder and runs the installer as the updater does
      (/RELAUNCH=1): asserts Setup stops with a non-zero exit code before installing anything,
      logs the backup failure, leaves no backup, and starts the installed app again (R29 a, b), and the wake listener
      it quit again too; then the Run value is removed and the listener closed;
    - runs it again unlocked with /RELAUNCH=1: asserts success, a second backup, the files
      reinstalled, the finished marker before the restart, and the app started again (R29 a);
    - Task 2.15: runs it while a process (a copy of ping.exe) still runs from the app folder for a few seconds, and
      processes of the same names run outside it ("CertiFried Studio App2", another folder): asserts Setup waits for
      the one inside only (logged with name and pid), backs up after the wait and finishes; then with the process
      running past the 60 s bound and /RELAUNCH=1: asserts Setup stops after 60 s without ending it, logs what still
      runs and the updater's marker, installs and backs up nothing, and starts the app again;
    - final review I4/I5: with the virtual camera's DLL held by another program (a dummy process that maps it, as
      Discord or a browser does once the camera is registered), first at the same version and then as an older
      version, a silent update succeeds, the program is still running (Setup closes no other program), the held DLL is
      kept and logged; once free, the older DLL is replaced. Backups named after a one-time change
      (-before-veyra-source, -before-studio-import, any other name) survive keep-5 pruning however old they are; only
      version and first-run backups are pruned, to the newest 5;
    - copies OBS settings again: a collection that exists only in the app's folder is not
      rewritten, the re-copied one is (fix round M3);
    - Task 4.1, first run on a fresh profile: with the settings folder moved aside, starts the installed app with
      CF_SMOKE_WIZARD=accept-all; the first-run wizard opens (rule F01) and answers every page with its "yes": a backup
      <stamp>-before-first-run, Studio's import through import.electron, a fixture plugin from a made-up OBS Studio
      program folder (CF_SMOKE_OBS_PROGRAM_DIR) into a made-up plugin folder (CF_SMOKE_PLUGIN_TARGET) through the
      elevated helper (CF_SMOKE_PLUGIN_UNELEVATED=denied makes the unelevated attempt report access denied; the runner
      elevates without a prompt), the tier's settings and hybrid MP4 in the copied profile; the app restarts itself,
      the OBS settings and scripts are copied, the browser dock profile follows at the restart, and the summary shows
      once; then the settings folder is put back;
    - Task 4.1 fix round 1 (ruling C1, review I2): with the wizard not done in the folder Setup filled, the app opens it
      once by itself without the OBS copy; the plain accept-all run copies the plugin as the user (never the elevated
      helper) and applies the tier and hybrid MP4 to the app's profile;
    - with the Run value back and the listener started, uninstalls with /VERYSILENT and asserts the app folder is gone
      and the settings stay, byte-identical ("Remove my settings" off, Task 4.3), the listener was asked to quit, no
      certifried-wake.exe runs and the Run value is gone;
    - Task 3.4, elevated only (CI's runner is; there it must run): installs with /ALLUSERS and asserts Program Files,
      Inno's uninstall entry in HKLM naming that folder, no per-user entry or folder, the all-users Start menu group,
      the settings and kept installer still per-user; Setup's wait matches a process in the Program Files folder;
      the uninstall removes the folder, the HKLM entry and the group and keeps the settings;
    - Task 4.3: installs per-user again and uninstalls with /REMOVESETTINGS=1 ("Remove my settings" on): asserts
      %APPDATA%\certifried-studio-app is gone, and %APPDATA%\obs-studio, %APPDATA%\CertiFried Studio and a folder named
      certifried-studio-app-nearby are byte-identical;
    - asserts %APPDATA%\obs-studio and the Electron Studio folders are byte-identical
      before and after (Review Focus 4).

  Prints "PASS" and exits 0 when every assert holds. Exits 1 on the first failed assert,
  printing which one. Exits 2 on a usage error or when refusing to run.

.EXAMPLE
  pwsh -NoProfile -File certifried\tests\installer-test.ps1 -Installer out\installer\CertiFried-Studio-33.0.3-cf.14-Setup.exe -Disposable
  (PowerShell 7: the Electron Studio fixture uses .NET's AesGcm.)
#>
param(
    [Parameter(Mandatory = $true)] [string] $Installer,
    [string] $Version = '',
    [switch] $Disposable,
    [int] $TimeoutSeconds = 600
)

Set-StrictMode -Version 3
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'electron-studio-fixture.ps1')

function Fail([string] $Name, [string] $Detail = '') {
    Write-Host "FAIL: $Name"
    if ($Detail) { Write-Host "      $Detail" }
    exit 1
}

function Check([bool] $Condition, [string] $Name, [string] $Detail = '') {
    if (-not $Condition) { Fail $Name $Detail }
    Write-Host "ok:   $Name"
}

# Relative path = SHA-256 for every file under $Root, sorted, so two snapshots compare as text.
function Get-TreeHashes([string] $Root) {
    if (-not (Test-Path -LiteralPath $Root -PathType Container)) { return @() }
    $full = (Resolve-Path -LiteralPath $Root).Path.TrimEnd('\')
    $lines = @(Get-ChildItem -LiteralPath $full -Recurse -File -Force | Sort-Object FullName | ForEach-Object {
            '{0}={1}' -f $_.FullName.Substring($full.Length + 1), (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash
        })
    return $lines
}

# Writes UTF-8 without a BOM, creating the folder. Long paths go through the \\?\ prefix.
function Write-Utf8([string] $Path, [string] $Text) {
    $long = if ($Path.Length -ge 240) { '\\?\' + $Path } else { $Path }
    [System.IO.Directory]::CreateDirectory([System.IO.Path]::GetDirectoryName($long)) | Out-Null
    [System.IO.File]::WriteAllText($long, $Text, [System.Text.UTF8Encoding]::new($false))
}

function Test-LongFile([string] $Path) { return [System.IO.File]::Exists('\\?\' + $Path) }
function Test-LongDir([string] $Path) { return [System.IO.Directory]::Exists('\\?\' + $Path) }

# certifried-studio.exe processes started from the installed app folder.
function Get-AppProcesses {
    return @(Get-Process -Name 'certifried-studio' -ErrorAction SilentlyContinue | Where-Object {
            try { $_.Path -and ($_.Path -ieq $AppExe) } catch { $false }
        })
}

# Waits up to $Seconds for the installed app to be running; returns whether it was seen.
function Wait-AppStarted([int] $Seconds) {
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        if (@(Get-AppProcesses).Count -gt 0) { return $true }
        Start-Sleep -Milliseconds 250
    }
    return $false
}

# Stops the app the installer restarted, and its browser helper processes, so the next step and the
# uninstall start clean (nothing may hold files in the settings or app folder).
function Stop-App {
    foreach ($p in Get-AppProcesses) {
        try { $p.Kill() } catch { }
        try { $null = $p.WaitForExit(30000) } catch { }
    }
    $prefix = $AppDir.TrimEnd('\') + '\'
    foreach ($p in @(Get-Process -Name 'obs-browser-page' -ErrorAction SilentlyContinue)) {
        $path = try { $p.Path } catch { $null }
        if ($path -and $path.StartsWith($prefix, [System.StringComparison]::OrdinalIgnoreCase)) {
            try { $p.Kill() } catch { }
            try { $null = $p.WaitForExit(30000) } catch { }
        }
    }
}

# The app's top-level windows (visible, with a title), for closing its main window and for a failure report.
Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.Runtime.InteropServices; using System.Text;
namespace CfInstallerTest {
public static class AppWindows {
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc p, IntPtr l);
    [DllImport("user32.dll")] static extern int GetWindowThreadProcessId(IntPtr h, out int pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] static extern IntPtr GetWindow(IntPtr h, uint cmd);
    [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    // "<hwnd>|<owned 0/1>|<title>" for each visible top-level window of the process that has a title.
    public static string[] List(int pid) {
        var o = new List<string>();
        EnumWindows((h, l) => {
            int id; GetWindowThreadProcessId(h, out id);
            if (id == pid && IsWindowVisible(h)) {
                var sb = new StringBuilder(512); GetWindowTextW(h, sb, 512);
                if (sb.Length > 0) o.Add(h.ToInt64() + "|" + (GetWindow(h, 4) != IntPtr.Zero ? 1 : 0) + "|" + sb);
            }
            return true;
        }, IntPtr.Zero);
        return o.ToArray();
    }
    public static bool Close(long hwnd) { return PostMessageW(new IntPtr(hwnd), 0x0010, IntPtr.Zero, IntPtr.Zero); }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindowW(string cls, string title);
    [DllImport("advapi32.dll", SetLastError = true)] static extern bool OpenProcessToken(IntPtr p, uint access, out IntPtr token);
    [DllImport("advapi32.dll", SetLastError = true)] static extern bool GetTokenInformation(IntPtr t, int cls, out int info, int len, out int ret);
    [DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    // This process's TokenElevationType: 1 Default, 2 Full, 3 Limited; 0 when it cannot be read.
    public static int ElevationType() {
        IntPtr t; if (!OpenProcessToken(GetCurrentProcess(), 8, out t)) return 0;
        int v, r; bool ok = GetTokenInformation(t, 18, out v, 4, out r); CloseHandle(t);
        return ok ? v : 0;
    }
    // WM_CLOSE to the first top-level window of the class (the wake listener's hidden window), as the app's switch does.
    public static bool CloseClass(string cls) {
        IntPtr h = FindWindowW(cls, null);
        return h != IntPtr.Zero && PostMessageW(h, 0x0010, IntPtr.Zero, IntPtr.Zero);
    }
}
}
'@

# Closes the app as a person would: WM_CLOSE to its main window, the one titled "CertiFried Studio <v> - Profile: ...
# - Scenes: ..." (BRANDING.md). Process.MainWindowHandle may instead name another top-level window of the app (a
# non-modal summary box or a floating dock, also titled "CertiFried Studio"), which only closes that window. Waits up
# to 60 s for the main window to appear; True when WM_CLOSE was posted to it.
function Close-AppMainWindow([System.Diagnostics.Process] $App) {
    $deadline = (Get-Date).AddSeconds(60)
    while (-not $App.HasExited -and ((Get-Date) -lt $deadline)) {
        $main = @([CfInstallerTest.AppWindows]::List($App.Id) | Where-Object { ($_ -split '\|', 3)[2] -match '^CertiFried Studio .* - Profile: ' })
        if ($main.Count -gt 0) { return [CfInstallerTest.AppWindows]::Close([long](($main[0] -split '\|', 3)[0])) }
        Start-Sleep -Milliseconds 500
    }
    return $false
}

# For a failed close: the app's windows and the end of its newest log.
function Write-AppState([System.Diagnostics.Process] $App) {
    if (-not $App.HasExited) {
        Write-Host 'The app''s windows (hwnd|owned|title):'
        foreach ($w in [CfInstallerTest.AppWindows]::List($App.Id)) { Write-Host "  $w" }
    }
    $newest = Get-ChildItem -LiteralPath (Join-Path $ConfigDir 'logs') -File -Filter '*.txt' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime | Select-Object -Last 1
    if ($newest) {
        Write-Host "End of $($newest.Name):"
        Get-Content -LiteralPath $newest.FullName -Tail 40 | ForEach-Object { Write-Host "  $_" }
    }
}

# Runs an installer or uninstaller, waits up to $TimeoutSeconds, returns its exit code.
function Invoke-Silently([string] $Exe, [string[]] $Arguments) {
    $p = Start-Process -FilePath $Exe -ArgumentList $Arguments -PassThru
    # Opening the handle now keeps ExitCode readable after the process exits.
    $null = $p.Handle
    if (-not $p.WaitForExit($TimeoutSeconds * 1000)) {
        try { $p.Kill() } catch { }
        Fail "$([System.IO.Path]::GetFileName($Exe)) finished within $TimeoutSeconds s" 'it may be waiting on a message box'
    }
    return $p.ExitCode
}

# ---------------------------------------------------------------- guard and inputs

if (-not $Disposable) {
    if ($env:GITHUB_ACTIONS -ne 'true') {
        Write-Host 'Refusing to run: this test writes into %APPDATA%\obs-studio and installs into the user profile.'
        Write-Host 'Run it only on a disposable runner or VM, with -Disposable.'
        exit 2
    }
    if (Test-Path -LiteralPath (Join-Path $env:APPDATA 'obs-studio')) {
        Write-Host 'Refusing to run: %APPDATA%\obs-studio already exists, so this may be a real OBS Studio profile.'
        Write-Host 'Run it only on a disposable runner or VM, with -Disposable.'
        exit 2
    }
}
if (-not (Test-Path -LiteralPath $Installer -PathType Leaf)) {
    Write-Host "Installer not found: $Installer"
    exit 2
}
$Installer = (Resolve-Path -LiteralPath $Installer).Path
if (-not $Version) {
    $m = [regex]::Match([System.IO.Path]::GetFileName($Installer), '^CertiFried-Studio-(\d+\.\d+\.\d+-cf\.\d+)-Setup\.exe$')
    if (-not $m.Success) {
        Write-Host 'Cannot read the version from the installer name; pass -Version <v>.'
        exit 2
    }
    $Version = $m.Groups[1].Value
}
if ($Version -notmatch '^\d+\.\d+\.\d+-cf\.\d+$') {
    Write-Host "Bad version: $Version (expected like 33.0.3-cf.14, no leading v)"
    exit 2
}

$AppDir = Join-Path $env:LOCALAPPDATA 'Programs\CertiFried Studio App'
$AppExe = Join-Path $AppDir 'bin\64bit\certifried-studio.exe'
$ConfigDir = Join-Path $env:APPDATA 'certifried-studio-app'
$ObsDir = Join-Path $env:APPDATA 'obs-studio'
$ElectronConfigDir = Join-Path $env:APPDATA 'CertiFried Studio'
$ElectronAppDir = Join-Path $env:LOCALAPPDATA 'Programs\CertiFried Studio'
$StartMenuGroup = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\CertiFried Studio App'
# Until cf.151 the group was "CertiFried Studio (new)"; an update removes its two shortcuts and, when empty, the group.
$OldStartMenuGroup = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\CertiFried Studio (new)'
$OldStartMenuLinks = @('CertiFried Studio.lnk', 'Uninstall CertiFried Studio.lnk')
$InstalledDir = Join-Path $ConfigDir 'updates\installed'
$InstalledExe = Join-Path $InstalledDir "$Version.exe"
$InstalledJson = Join-Path $InstalledDir 'installed.json'
$BackupsDir = Join-Path $ConfigDir 'backups'
$LogDir = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { $env:TEMP }
# The wake listener (wake-to-open Task 6b) and its switch, the HKCU Run value (certifried/shared/wake-names.hpp).
# Ruling R17: its own folder, bin\64bit\wake (wake-names.hpp kListenerInApp).
$WakeDir = Join-Path $AppDir 'bin\64bit\wake'
$WakeExe = Join-Path $WakeDir 'certifried-wake.exe'
$WakeModelDir = Join-Path $WakeDir 'wake-model'
$WakeRunKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$WakeRunValue = 'CertiFried Studio wake'
$WakeWindowClass = 'CertiFriedWake'

# The Run value's text, or $null when there is none.
function Get-WakeRunValue {
    $k = Get-Item -LiteralPath $WakeRunKey -ErrorAction SilentlyContinue
    if (-not $k) { return $null }
    return $k.GetValue($WakeRunValue, $null)
}
# Turns the listener's switch on the way the app's Tools item does: the Run value holds the quoted exe path.
function Set-WakeRunValue {
    if (-not (Test-Path -LiteralPath $WakeRunKey)) { New-Item -Path $WakeRunKey -Force | Out-Null }
    Set-ItemProperty -LiteralPath $WakeRunKey -Name $WakeRunValue -Value ('"' + $WakeExe + '"')
}
function Remove-WakeRunValue {
    Remove-ItemProperty -LiteralPath $WakeRunKey -Name $WakeRunValue -ErrorAction SilentlyContinue
}
# certifried-wake.exe processes started from the installed app folder.
function Get-InstalledWake {
    return @(Get-Process -Name 'certifried-wake' -ErrorAction SilentlyContinue | Where-Object {
            try { $_.Path -and ($_.Path -ieq $WakeExe) } catch { $false }
        })
}
# Waits up to $Seconds for the installed listener to run as a process other than $NotPids; returns it, or $null.
function Wait-WakeStarted([int] $Seconds, [int[]] $NotPids) {
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        $p = @(Get-InstalledWake | Where-Object { $NotPids -notcontains $_.Id })
        if ($p.Count -gt 0) { $null = $p[0].Handle; return $p[0] }
        Start-Sleep -Milliseconds 250
    }
    return $null
}
# Runs $Exe $Arguments as this user with the Limited (UAC-filtered) token: a scheduled task with RunLevel Limited in this
# interactive session (a Full token exists only for an interactive split-token logon). With -Wait it waits up to
# $TimeoutSeconds and returns the exit code (cmd writes it to a file); without, it returns at once (the task stays
# registered until Remove-LimitedTasks). Its files go under %TEMP%, which the Limited token can write.
$script:LimitedTasks = @()
function Invoke-Limited([string] $Exe, [string] $Arguments, [switch] $Wait, [int] $TimeoutSeconds = 600) {
    $id = [System.Guid]::NewGuid().ToString('N').Substring(0, 10)
    $dir = Join-Path $env:TEMP "cf-limited-$id"
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $done = Join-Path $dir 'exit-code.txt'
    $cmd = Join-Path $dir 'run.cmd'
    $line = if ($Wait) { "`"$Exe`" $Arguments`r`n>`"$done`" echo %ERRORLEVEL%" } else { "start `"`" `"$Exe`" $Arguments`r`n>`"$done`" echo started" }
    [System.IO.File]::WriteAllText($cmd, "@echo off`r`n$line`r`n", [System.Text.Encoding]::ASCII)
    $name = "cf-installer-test-limited-$id"
    $action = New-ScheduledTaskAction -Execute (Join-Path $env:SystemRoot 'System32\cmd.exe') -Argument "/c `"$cmd`""
    $principal = New-ScheduledTaskPrincipal -UserId ([Security.Principal.WindowsIdentity]::GetCurrent().Name) -LogonType Interactive -RunLevel Limited
    $settings = New-ScheduledTaskSettingsSet -ExecutionTimeLimit (New-TimeSpan -Minutes 30) -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
    Register-ScheduledTask -TaskName $name -Action $action -Principal $principal -Settings $settings | Out-Null
    $script:LimitedTasks += $name
    Start-ScheduledTask -TaskName $name
    $deadline = (Get-Date).AddSeconds($(if ($Wait) { $TimeoutSeconds } else { 60 }))
    while (-not (Test-Path -LiteralPath $done) -and ((Get-Date) -lt $deadline)) { Start-Sleep -Milliseconds 500 }
    Check (Test-Path -LiteralPath $done) "limited token: $([System.IO.Path]::GetFileName($Exe)) ran from a RunLevel Limited task" $dir
    if ($Wait) { return [int]((Get-Content -LiteralPath $done -Raw).Trim()) }
    return 0
}
function Remove-LimitedTasks {
    foreach ($n in $script:LimitedTasks) { Unregister-ScheduledTask -TaskName $n -Confirm:$false -ErrorAction SilentlyContinue }
    $script:LimitedTasks = @()
}
# Starts the installed listener the way the Run value does at sign-in, and waits for its window (it opens no mic on the
# runner, which has no audio device: it just waits for one). -Limited: with this user's Limited token.
function Start-WakeListener([string] $Step, [switch] $Limited) {
    if ($Limited) { $null = Invoke-Limited $WakeExe '' }
    else { $s = Start-Process -FilePath $WakeExe -WorkingDirectory (Split-Path -Parent $WakeExe) -PassThru; $null = $s.Handle }
    $p = Wait-WakeStarted 30 @()
    Check ($null -ne $p) "${Step}: the wake listener runs before it"
    Start-Sleep -Seconds 2
    Check (-not $p.HasExited) "${Step}: the wake listener keeps running" "exit code $(if ($p.HasExited) { $p.ExitCode })"
    return $p
}
# Closes the installed listener as the app's switch does (WM_CLOSE to its hidden window) and asserts it exits.
function Stop-WakeListener([string] $Step) {
    $running = @(Get-InstalledWake)
    Check ($running.Count -eq 1) "${Step}: one wake listener runs before it is closed" "$($running.Count) running"
    Check ([CfInstallerTest.AppWindows]::CloseClass($WakeWindowClass)) "${Step}: WM_CLOSE posted to the wake listener's window"
    Check ($running[0].WaitForExit(10000)) "${Step}: the wake listener exits on WM_CLOSE"
}

Write-Host "Installer: $Installer"
Write-Host "Version:   $Version"

# The test writes its own Electron Studio folders and compares them at the end: a real Electron Studio's settings
# (pairing, secrets) or install must never be overwritten, so it refuses to run, even with -Disposable, when either
# folder exists.
foreach ($d in @($ElectronConfigDir, $ElectronAppDir)) {
    if (Test-Path -LiteralPath $d) {
        Write-Host "Refusing to run: $d already exists, so this may be a real Electron Studio. The test would overwrite it."
        exit 2
    }
}

# The asserts below (exactly 1 backup, settings copied) need a clean profile.
Check (-not (Test-Path -LiteralPath $ConfigDir)) 'precondition: no CertiFried Studio settings folder yet' $ConfigDir
Check (-not (Test-Path -LiteralPath $AppDir)) 'precondition: CertiFried Studio App not installed yet' $AppDir
Check ($null -eq (Get-WakeRunValue)) 'precondition: no "CertiFried Studio wake" Run value yet' "$(Get-WakeRunValue)"
Check (@(Get-Process -Name 'certifried-wake' -ErrorAction SilentlyContinue).Count -eq 0) 'precondition: no certifried-wake.exe runs'
# Fix round 1: a per-user Setup started from a Full (UAC-elevated) token must not start the listener (it would run
# elevated). Which case this runner is decides the wake asserts below; both are checked when it is Full.
$RunnerElevation = [CfInstallerTest.AppWindows]::ElevationType()
$RunnerElevationName = @{ 1 = 'Default'; 2 = 'Full'; 3 = 'Limited' }[$RunnerElevation]
Check ($null -ne $RunnerElevationName) 'precondition: this process''s token elevation type can be read' "$RunnerElevation"
$RunnerFull = ($RunnerElevation -eq 2)
Write-Host "Token elevation type of this test (and of the Setups it starts): $RunnerElevationName"
$NotStartedElevated = 'CertiFried: not starting the wake listener: this Setup runs as administrator (it was started from an elevated program), and so would the listener; it starts at the next sign-in'

# ---------------------------------------------------------------- fixture and snapshot

New-Item -ItemType Directory -Force -Path (Join-Path $ObsDir 'basic\scenes') | Out-Null
$fixtureJson = '{"name":"Fixture"}'
[System.IO.File]::WriteAllText((Join-Path $ObsDir 'basic\scenes\Fixture.json'), $fixtureJson)
[System.IO.File]::WriteAllText((Join-Path $ObsDir 'global.ini'), "[General]`r`nFirstRun=true`r`n")
# OBS 31 and later keep FirstRun in user.ini: without it the first start of the copy asks about the auto-configuration
# wizard, and that box would keep the app from closing when its window is closed (step 1b).
[System.IO.File]::WriteAllText((Join-Path $ObsDir 'user.ini'), "[General]`r`nFirstRun=true`r`n`r`n[Basic]`r`nProfile=Fixture`r`nProfileDir=Fixture`r`n")
# Task 4.1: a profile that records to plain MP4, which the first-run wizard offers to switch to hybrid MP4 (step 5b).
# A 2560x1440 canvas, larger than any tier's (Task 4.4a: the wizard's tier keeps an imported profile's canvas).
Write-Utf8 (Join-Path $ObsDir 'basic\profiles\Fixture\basic.ini') "[General]`r`nName=Fixture`r`n`r`n[Output]`r`nMode=Simple`r`n`r`n[SimpleOutput]`r`nRecFormat2=mp4`r`nVBitrate=2500`r`n`r`n[Video]`r`nBaseCX=2560`r`nBaseCY=1440`r`nOutputCX=2560`r`nOutputCY=1440`r`n"

# R29 d: a collection that loads a script from stock OBS's scripts folder, the way OBS saves it
# (forward slashes, UTF-8), plus a script elsewhere and non-ASCII text that must stay as they are.
$appDataFwd = $env:APPDATA.TrimEnd('\').Replace('\', '/')
$scriptText = "-- installer-test fixture script`n"
Write-Utf8 (Join-Path $ObsDir 'scripts\fixture.lua') $scriptText
$scriptsName = 'Scripts ' + [char]0x2713 + ' ' + [char]0x00E9
$obsScriptPath = "$appDataFwd/obs-studio/scripts/fixture.lua"
$copiedScriptPath = "$appDataFwd/certifried-studio-app/scripts/fixture.lua"
$otherScriptPath = 'C:/Program Files/obs-studio/data/obs-plugins/frontend-tools/scripts/countdown.lua'
$scriptsJson = "{`n    `"name`": `"$scriptsName`",`n    `"modules`": {`n        `"scripts-tool`": [`n" +
    "            {`n                `"path`": `"$obsScriptPath`",`n                `"settings`": {}`n            },`n" +
    "            {`n                `"path`": `"$otherScriptPath`",`n                `"settings`": {}`n            }`n" +
    "        ]`n    }`n}"
Write-Utf8 (Join-Path $ObsDir 'basic\scenes\Scripts.json') $scriptsJson

# R29 b: an obs-browser profile with a cache (not copied) and Local Storage (copied).
Write-Utf8 (Join-Path $ObsDir 'plugin_config\obs-browser\Default\Cache\Cache_Data\data_0') 'cache'
Write-Utf8 (Join-Path $ObsDir 'plugin_config\obs-browser\Default\Local Storage\leveldb\000003.log') 'local storage'

# Electron Studio's settings folder, which the app's first start imports from (step 1b), and sentinels in both Electron
# Studio folders. Neither the installer nor the app may change anything in them.
$electron = New-ElectronStudioFixture -Dir $ElectronConfigDir
foreach ($d in @($ElectronConfigDir, $ElectronAppDir)) {
    New-Item -ItemType Directory -Force -Path $d | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $d 'installer-test-sentinel.txt'), 'must survive')
}

$obsBefore = (Get-TreeHashes $ObsDir) -join "`n"
$electronConfigBefore = (Get-TreeHashes $ElectronConfigDir) -join "`n"
$electronAppBefore = (Get-TreeHashes $ElectronAppDir) -join "`n"
Check ($obsBefore -ne '') 'fixture: obs-studio snapshot is not empty'

# ---------------------------------------------------------------- 1. fresh install with copyobs

# The old "(new)" group with a file the user put there: Setup removes only its own two shortcuts and keeps the group.
New-Item -ItemType Directory -Force -Path $OldStartMenuGroup | Out-Null
foreach ($n in $OldStartMenuLinks + @('my-notes.txt')) { [System.IO.File]::WriteAllText((Join-Path $OldStartMenuGroup $n), 'old') }

# The wake listener's switch is on before the first install (as the app's Tools item writes it: the quoted exe path).
Set-WakeRunValue
$log1 = Join-Path $LogDir 'cf-install-1.log'
$code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/TASKS="copyobs"', "/LOG=`"$log1`"")
Check ($code -eq 0) 'install 1: exit code 0' "exit code $code"

Check (Test-Path -LiteralPath $AppExe -PathType Leaf) 'install 1: bin\64bit\certifried-studio.exe installed' $AppExe
$pdbs = @(Get-ChildItem -LiteralPath $AppDir -Recurse -File -Force -Filter '*.pdb')
Check ($pdbs.Count -eq 0) 'install 1: no .pdb files installed' "$($pdbs.Count) found"
Check (-not (Test-Path -LiteralPath (Join-Path $AppDir 'bin\64bit\certifried-smoke-test.txt'))) 'install 1: no smoke test marker installed (final review m9)'
foreach ($n in @('certifried-manifest.json', '.certifried-package-out', 'portable_mode.txt')) {
    Check (-not (Test-Path -LiteralPath (Join-Path $AppDir $n))) "install 1: $n not installed"
}
Check (Test-Path -LiteralPath $StartMenuGroup -PathType Container) 'install 1: Start menu group created' $StartMenuGroup
Check (Test-Path -LiteralPath (Join-Path $StartMenuGroup 'CertiFried Studio App.lnk') -PathType Leaf) 'install 1: the Start menu shortcut is "CertiFried Studio App"'
foreach ($n in $OldStartMenuLinks) {
    Check (-not (Test-Path -LiteralPath (Join-Path $OldStartMenuGroup $n))) "install 1: the old group's $n was removed"
}
Check (Test-Path -LiteralPath (Join-Path $OldStartMenuGroup 'my-notes.txt') -PathType Leaf) 'install 1: the old group is kept while another file is in it'
Remove-Item -LiteralPath $OldStartMenuGroup -Recurse -Force
$displayName = (Get-ItemProperty -LiteralPath 'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{8F3C2A51-6B7D-4E2F-9A10-3C5D7E9B1F42}_is1').DisplayName
Check ($displayName -ceq "CertiFried Studio App $Version") 'install 1: Settings > Apps lists "CertiFried Studio App <version>"' $displayName
# Task 4.3 fix round 1: an uninstall started from Settings > Apps or from the Start menu writes a log (/LOG), so "Remove
# my settings" can always say in the log why something was not removed.
$userEntry = 'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{8F3C2A51-6B7D-4E2F-9A10-3C5D7E9B1F42}_is1'
$uninstallString = (Get-ItemProperty -LiteralPath $userEntry).UninstallString
Check ($uninstallString -match '"[^"]+unins000\.exe" /LOG$') 'install 1: Settings > Apps starts the uninstaller with /LOG (UninstallLogging)' $uninstallString
$uninstallLink = Join-Path $StartMenuGroup 'Uninstall CertiFried Studio App.lnk'
$linkArgs = (New-Object -ComObject WScript.Shell).CreateShortcut($uninstallLink).Arguments
Check ($linkArgs -ceq '/LOG') 'install 1: the Start menu uninstall shortcut passes /LOG' $linkArgs

$copiedFixture = Join-Path $ConfigDir 'basic\scenes\Fixture.json'
Check (Test-Path -LiteralPath $copiedFixture -PathType Leaf) 'install 1: OBS scene collection copied' $copiedFixture
Check ([System.IO.File]::ReadAllText($copiedFixture) -eq $fixtureJson) 'install 1: copied scene collection is unchanged'
Check (Test-Path -LiteralPath (Join-Path $ConfigDir 'global.ini') -PathType Leaf) 'install 1: global.ini copied'
Check (-not (Test-Path -LiteralPath $BackupsDir)) 'install 1: no backup on a fresh install'

# R29 d: scripts\ copied, and the copied collection points at the copy.
$copiedScript = Join-Path $ConfigDir 'scripts\fixture.lua'
Check (Test-Path -LiteralPath $copiedScript -PathType Leaf) 'install 1: scripts\ copied' $copiedScript
Check ([System.IO.File]::ReadAllText($copiedScript) -ceq $scriptText) 'install 1: copied script is unchanged'
$copiedScriptsJson = Join-Path $ConfigDir 'basic\scenes\Scripts.json'
try { $scenes = [System.IO.File]::ReadAllText($copiedScriptsJson, [System.Text.Encoding]::UTF8) | ConvertFrom-Json }
catch { Fail 'install 1: copied Scripts.json is valid JSON' $_.Exception.Message }
$paths = @($scenes.modules.'scripts-tool' | ForEach-Object { $_.path })
Check ($paths.Count -eq 2) 'install 1: copied Scripts.json still has 2 scripts' "$($paths.Count) found"
Check ($paths[0] -ceq $copiedScriptPath) 'install 1: script path into obs-studio\scripts now points at the copy' $paths[0]
Check ($paths[1] -ceq $otherScriptPath) 'install 1: script path elsewhere unchanged' $paths[1]
Check ($scenes.name -ceq $scriptsName) 'install 1: non-ASCII collection name unchanged' $scenes.name
# Fix round M4: the script path left unchanged is reported (a message box, suppressed here, and the log).
$log1Text = Get-Content -LiteralPath $log1 -Raw
Check ($log1Text.Contains("CertiFried: 1 script path(s) outside OBS Studio's scripts folder were left unchanged")) 'install 1: Setup reports the 1 script path left outside the scripts folder'
Check ($log1Text.Contains('CertiFried: setup finished')) 'install 1: Setup log has the finished marker'
$browserCopy = Join-Path $ConfigDir 'plugin_config\obs-browser\Default'
Check (Test-Path -LiteralPath (Join-Path $browserCopy 'Local Storage\leveldb\000003.log') -PathType Leaf) 'install 1: obs-browser Local Storage copied'
Check (-not (Test-Path -LiteralPath (Join-Path $browserCopy 'Cache'))) 'install 1: obs-browser Cache not copied'

Check (Test-Path -LiteralPath $InstalledExe -PathType Leaf) "install 1: updates\installed\$Version.exe kept" $InstalledExe

# Wake-to-open Task 6b: the listener, the two DLLs it loads and exactly its model files, in its own folder (R17).
foreach ($n in @('certifried-wake.exe', 'sherpa-onnx-c-api.dll', 'onnxruntime.dll')) {
    Check (Test-Path -LiteralPath (Join-Path $WakeDir $n) -PathType Leaf) "install 1: bin\64bit\wake\$n installed (wake listener)"
}
foreach ($n in @('certifried-wake.exe', 'sherpa-onnx-c-api.dll', 'onnxruntime.dll', 'onnxruntime_providers_shared.dll', 'wake-model', 'wake-licenses')) {
    Check (-not (Test-Path -LiteralPath (Join-Path $AppDir "bin\64bit\$n"))) "install 1: no bin\64bit\$n next to certifried-studio.exe (R17)"
}
$wakeDirItems = @(Get-ChildItem -LiteralPath $WakeDir -Force | ForEach-Object { $_.Name } | Sort-Object)
Check (($wakeDirItems -join '|') -ceq 'certifried-wake.exe|onnxruntime.dll|sherpa-onnx-c-api.dll|wake-licenses|wake-model') 'install 1: bin\64bit\wake holds exactly the listener, its two DLLs, wake-model and wake-licenses (no .pdb, no providers DLL)' ($wakeDirItems -join ', ')
$wakeModelFiles = @(Get-ChildItem -LiteralPath $WakeModelDir -Recurse -Force | ForEach-Object { $_.FullName.Substring($WakeModelDir.Length + 1) } | Sort-Object)
$wakeModelExpected = @('bpe.vocab', 'decoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx', 'encoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx',
    'joiner-epoch-12-avg-2-chunk-16-left-64.int8.onnx', 'tokens.txt')
Check (($wakeModelFiles -join '|') -ceq ($wakeModelExpected -join '|')) 'install 1: bin\64bit\wake\wake-model holds exactly the int8 model, tokens.txt and bpe.vocab' ($wakeModelFiles -join ', ')
# R12: the licence texts of sherpa-onnx (also the model's) and onnxruntime, exactly those.
$wakeLicDir = Join-Path $WakeDir 'wake-licenses'
$wakeLicFiles = @(Get-ChildItem -LiteralPath $wakeLicDir -Recurse -Force | ForEach-Object { $_.Name } | Sort-Object)
Check (($wakeLicFiles -join '|') -ceq 'onnxruntime-LICENSE.txt|onnxruntime-ThirdPartyNotices.txt|sherpa-onnx-LICENSE.txt') 'install 1: bin\64bit\wake\wake-licenses holds exactly the three licence texts' ($wakeLicFiles -join ', ')
Check ($log1Text.Contains("CertiFried: no wake listener runs from $AppDir")) 'install 1: Setup looked for a running wake listener first'
Check ($log1Text.Contains("CertiFried: Setup's elevation type: $RunnerElevationName (per-user install)")) 'install 1: Setup logs its elevation type (the test''s)'
if ($RunnerFull) {
    # Setup has this test's Full token: the listener would run elevated, so it is not started (fix round 1).
    Check ($log1Text.Contains($NotStartedElevated)) 'install 1 (Full token): Setup did not start the wake listener, and says why'
    Start-Sleep -Seconds 5
    Check (@(Get-Process -Name 'certifried-wake' -ErrorAction SilentlyContinue).Count -eq 0) 'install 1 (Full token): no wake listener runs'
}
else {
    # The Run value was there, so Setup started the listener (as the original user).
    $wake1 = Wait-WakeStarted 30 @()
    Check ($null -ne $wake1) 'install 1: the wake listener runs after the install (its Run value was there)'
    Check ($log1Text.Contains("CertiFried: started the wake listener $WakeExe (after the install)")) 'install 1: Setup log says it started the wake listener'
    Check (-not $log1Text.Contains('CertiFried: not starting the wake listener: this Setup runs as administrator')) 'install 1: Setup did not refuse the start'
    # The steps up to the next install run without it.
    Stop-WakeListener 'install 1'
}

# R23: installed.json records the SHA-256 (lowercase hex) of the kept installer.
function Assert-InstalledRecord([string] $Step) {
    Check (Test-Path -LiteralPath $InstalledJson -PathType Leaf) "${Step}: installed.json exists" $InstalledJson
    try { $records = Get-Content -LiteralPath $InstalledJson -Raw | ConvertFrom-Json }
    catch { Fail "${Step}: installed.json is valid JSON" $_.Exception.Message }
    $props = @($records.PSObject.Properties)
    foreach ($p in $props) {
        Check (($p.Name -cmatch '^\d+\.\d+\.\d+-cf\.\d+$') -and ($p.Value -is [string]) -and ($p.Value -cmatch '^[0-9a-f]{64}$')) `
            "${Step}: installed.json entry $($p.Name) is well-formed" "$($p.Name) = $($p.Value)"
    }
    $record = $props | Where-Object { $_.Name -eq $Version } | Select-Object -First 1
    Check ($null -ne $record) "${Step}: installed.json has a record for $Version"
    $actual = (Get-FileHash -LiteralPath $InstalledExe -Algorithm SHA256).Hash.ToLower()
    Check ($record.Value -ceq $actual) "${Step}: installed.json record equals the SHA-256 of $Version.exe" "record $($record.Value), file $actual"
}
Assert-InstalledRecord 'install 1'

# ---------------------------------------------------------------- 1b. first app start: the Studio import (Task 2.12)

# The app must not check GitHub for updates during the test.
$updaterJson = Join-Path $ConfigDir 'plugin_config\certifried-bridge\updater.json'
Write-Utf8 $updaterJson ('{"channel":"stable","lastCheck":' + [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() + '}')

$StudioDir = Join-Path $ConfigDir 'studio'
# Task 4.1 (ruling C1): Setup marks its OBS copy, so the app's first-run wizard opens once without its own copy. That run
# is step 5c; here the wizard is marked done, so this start is the plain first start Task 2.12 tests.
$SetupCopiedMark = Join-Path $ConfigDir 'plugin_config\certifried-bridge\setup-copied-obs'
$WizardDoneMark = Join-Path $ConfigDir 'plugin_config\certifried-bridge\first-run.done'
Check (Test-Path -LiteralPath $SetupCopiedMark -PathType Leaf) 'install 1: Setup marked its OBS copy for the first-run wizard (ruling C1)'
Write-Utf8 $WizardDoneMark 'done'
$EngineDir = Join-Path $AppDir 'studio-engine'
Check (-not (Test-Path -LiteralPath $StudioDir)) 'start 1: no studio\ folder before the first start' $StudioDir
Check (Test-Path -LiteralPath (Join-Path $EngineDir 'node.exe') -PathType Leaf) 'install 1: studio-engine\node.exe installed'
foreach ($f in @('streamdeck\com.certifried.studio.streamDeckPlugin', 'loupedeck\CertiFried.lplug4')) {
    Check (Test-Path -LiteralPath (Join-Path $EngineDir $f) -PathType Leaf) "install 1: studio-engine\$f installed (R18)"
}
# Task 5.3: Veyra's headless engine and its licence ship in veyra-headless\.
foreach ($f in @('veyra-headless.exe', 'LICENSE', 'SOURCE.txt')) {
    Check (Test-Path -LiteralPath (Join-Path $AppDir "veyra-headless\$f") -PathType Leaf) "install 1: veyra-headless\$f installed (Task 5.3)"
}
# Task 5.4: the "Veyra (enhanced capture)" source.
Check (Test-Path -LiteralPath (Join-Path $AppDir 'obs-plugins\64bit\veyra-source.dll') -PathType Leaf) "install 1: obs-plugins\64bit\veyra-source.dll installed (Task 5.4)"

# processes running from the installed studio-engine folder (the engine's node.exe and the helpers it starts). Windows
# reports a process's path as it was started, so the folder's 8.3 short form counts too.
$EnginePrefixes = @($EngineDir.TrimEnd('\') + '\')
try { $EnginePrefixes += (New-Object -ComObject Scripting.FileSystemObject).GetFolder($EngineDir).ShortPath.TrimEnd('\') + '\' } catch { }
function Get-EngineProcesses {
    return @(Get-CimInstance Win32_Process | Where-Object {
            $path = $_.ExecutablePath
            $path -and @($EnginePrefixes | Where-Object { $path.StartsWith($_, [System.StringComparison]::OrdinalIgnoreCase) }).Count -gt 0
        })
}

$app = Start-Process -FilePath $AppExe -WorkingDirectory (Split-Path -Parent $AppExe) -PassThru
$null = $app.Handle
$marker = Join-Path $StudioDir '.electron-import.json'
$state = $null
$enginesSeen = 0
$deadline = (Get-Date).AddSeconds(180)
while ((Get-Date) -lt $deadline -and -not $app.HasExited) {
    $enginesSeen = [Math]::Max($enginesSeen, @(Get-EngineProcesses).Count)
    if (Test-Path -LiteralPath $marker -PathType Leaf) {
        try { $state = (Get-Content -LiteralPath $marker -Raw | ConvertFrom-Json).state } catch { $state = $null }
        if ($state -eq 'done') { break }
    }
    Start-Sleep -Milliseconds 500
}
Check (-not $app.HasExited) 'start 1: the app is still running' "exit code $(if ($app.HasExited) { $app.ExitCode })"
Check ($state -eq 'done') 'start 1: the Studio import ran (studio\.electron-import.json says done)' "state: $state"

$imported = Get-Content -LiteralPath (Join-Path $StudioDir 'settings.json') -Raw | ConvertFrom-Json
Check ($imported.sound.masterVolume -eq $electron.MasterVolume) 'start 1: Electron Studio settings imported (sound.masterVolume)' "$($imported.sound.masterVolume)"
Check ($imported.app.theme -ceq $electron.Theme) 'start 1: Electron Studio settings imported (app.theme)' "$($imported.app.theme)"
$appSecrets = Get-Content -LiteralPath (Join-Path $StudioDir 'secrets.json') -Raw | ConvertFrom-Json -AsHashtable
foreach ($name in $electron.Secrets.Keys) {
    $entry = $appSecrets[$name]
    Check (($null -ne $entry) -and ($entry.scheme -ceq 'dpapi')) "start 1: secret $name imported as DPAPI"
    Check ((Open-DpapiText $entry.data) -ceq $electron.Secrets[$name]) "start 1: secret $name opens to Electron Studio's value"
}
$soundCopy = Join-Path $StudioDir $electron.Sound
Check ((Test-Path -LiteralPath $soundCopy -PathType Leaf) -and ((Get-FileHash -LiteralPath $soundCopy).Hash -eq (Get-FileHash -LiteralPath (Join-Path $ElectronConfigDir $electron.Sound)).Hash)) 'start 1: Electron Studio sound copied' $soundCopy
$importBackups = @(Get-ChildItem -LiteralPath $BackupsDir -Directory -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{4}-\d{2}-\d{2}_\d{6}-before-studio-import(-\d+)?$' })
Check ($importBackups.Count -eq 1) 'start 1: a backup <yyyy-mm-dd_hhnnss>-before-studio-import exists' "$($importBackups.Count) found"
Check (Test-Path -LiteralPath (Join-Path $importBackups[0].FullName 'basic\scenes\Fixture.json') -PathType Leaf) 'start 1: the import backup holds the settings from before the import'
Check (((Get-TreeHashes $ElectronConfigDir) -join "`n") -ceq $electronConfigBefore) 'start 1: %APPDATA%\CertiFried Studio is byte-identical after the import'
Check ($enginesSeen -ge 1) 'start 1: studio-engine ran from the installed folder' "$enginesSeen processes"

# Close the window as a person would; the app exits, and the engine's job takes every studio-engine process with it.
$closePosted = Close-AppMainWindow $app
$exited = $app.WaitForExit(60000)
if (-not $exited) { Write-Host "WM_CLOSE posted to the main window: $closePosted"; Write-AppState $app; Stop-App }
Check $exited 'start 1: the app exits when its window is closed'
$left = @(Get-EngineProcesses)
$sw = [System.Diagnostics.Stopwatch]::StartNew()
while ($left.Count -gt 0 -and $sw.ElapsedMilliseconds -lt 10000) { Start-Sleep -Milliseconds 250; $left = @(Get-EngineProcesses) }
Check ($left.Count -eq 0) 'start 1: no studio-engine process left within 10 s of the exit' (($left | ForEach-Object { "$($_.Name) pid $($_.ProcessId)" }) -join ', ')

# ---------------------------------------------------------------- 2. re-install, as the updater runs it

# Edit the copied scene collection so a silent update re-copying OBS settings would show up.
$userEditedJson = '{"name":"UserEdited"}'
[System.IO.File]::WriteAllText($copiedFixture, $userEditedJson)

# R29 b: an obs-browser file whose path is over 260 characters (more again inside a backup), which
# must be backed up, and cache folders, which must not be.
$browserDir = Join-Path $ConfigDir 'plugin_config\obs-browser\Default'
$deepRel = 'IndexedDB\https_dock.example.com_0.indexeddb.leveldb'
foreach ($i in 1..6) { $deepRel += '\' + ('deep-folder-{0}-' -f $i) + ('x' * 24) }
$deepRel += '\000005.ldb'
$deepFile = Join-Path $browserDir $deepRel
$deepText = 'long path content'
Write-Utf8 $deepFile $deepText
Check ($deepFile.Length -gt 260) 'fixture: obs-browser file path is over 260 characters' "$($deepFile.Length) characters"
Check (Test-LongFile $deepFile) 'fixture: long-path file exists'
Write-Utf8 (Join-Path $browserDir 'Network\Cookies') 'cookies'
$cacheRels = @('Cache\Cache_Data\data_1', 'Code Cache\js\index', 'GPUCache\data_0', 'Service Worker\CacheStorage\abc\index')
foreach ($r in $cacheRels) { Write-Utf8 (Join-Path $browserDir $r) 'cache' }

# R12: Studio's downloaded voice models and CUDA runtime and its logs are not backed up; the rest of studio\ is, also a
# file named cuda-* and folders named models or logs elsewhere.
$studioSkipped = @('voice\models\ggml-base.en.bin', 'voice\cuda-12.4.1\cublas64_12.dll', 'voice\cuda-11.8\cudart64_110.dll', 'logs\installer-test.log')
$studioKept = @('settings.json', 'voice\cuda-notes.txt', 'voice\phrases\keep.json', 'Sounds\models\keep.wav', 'Sounds\logs\keep.wav')
foreach ($r in $studioSkipped + $studioKept) { if (-not (Test-Path -LiteralPath (Join-Path $StudioDir $r))) { Write-Utf8 (Join-Path $StudioDir $r) 'r12' } }

# An update from a version that made the "(new)" group: the group goes.
New-Item -ItemType Directory -Force -Path $OldStartMenuGroup | Out-Null
foreach ($n in $OldStartMenuLinks) { [System.IO.File]::WriteAllText((Join-Path $OldStartMenuGroup $n), 'old') }

# Wake-to-open Task 6b: the listener runs (its switch still on) while the update installs, and a program of the same name
# runs from outside the app folder (a copy of ping.exe), which Setup must leave alone.
# With a Full runner token, the listener and this Setup run with the Limited token, as at a normal sign-in and update,
# so the start after the install is checked there too.
$wakeA = Start-WakeListener 'install 2' -Limited:$RunnerFull
$WakeOutsideDir = Join-Path $LogDir 'cf-wake-outside'
$WakeOutside = Join-Path $WakeOutsideDir 'bin\64bit\wake\certifried-wake.exe'
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $WakeOutside) | Out-Null
Copy-Item -LiteralPath (Join-Path $env:SystemRoot 'System32\PING.EXE') -Destination $WakeOutside -Force
$wakeOutsideProc = Start-Process -FilePath $WakeOutside -ArgumentList @('-n', '600', '127.0.0.1') -WindowStyle Hidden -PassThru
$null = $wakeOutsideProc.Handle

if ($RunnerFull) {
    # The Limited token may not read the workspace: Setup and its log go under %TEMP%.
    $limitedDir = Join-Path $env:TEMP 'cf-install-2-limited'
    New-Item -ItemType Directory -Force -Path $limitedDir | Out-Null
    $limitedSetup = Join-Path $limitedDir ([System.IO.Path]::GetFileName($Installer))
    Copy-Item -LiteralPath $Installer -Destination $limitedSetup -Force
    $log2 = Join-Path $limitedDir 'cf-install-2.log'
    $code = Invoke-Limited $limitedSetup "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG=`"$log2`"" -Wait -TimeoutSeconds $TimeoutSeconds
}
else {
    $log2 = Join-Path $LogDir 'cf-install-2.log'
    $code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$log2`"")
}
Check ($code -eq 0) 'install 2: exit code 0' "exit code $code"
$log2Text = Get-Content -LiteralPath $log2 -Raw
if ($RunnerFull) {
    Check ($log2Text.Contains("CertiFried: Setup's elevation type: Limited (per-user install)")) 'install 2 (Limited token): Setup ran with the Limited token'
}
$asked2 = $log2Text.IndexOf("CertiFried: asked the wake listener to quit (pid $($wakeA.Id))")
Check ($asked2 -ge 0) 'install 2: Setup asked the running wake listener to quit'
Check ($log2Text -match 'CertiFried: the wake listener quit \(after \d+\.\d s\)') 'install 2: the wake listener quit when asked'
Check (-not $log2Text.Contains('CertiFried: ended the wake listener')) 'install 2: Setup did not have to end it'
Check ($wakeA.WaitForExit(5000)) 'install 2: the wake listener that ran before the update has exited'
$noProcess2 = $log2Text.IndexOf('CertiFried: no process is running from')
Check (($noProcess2 -gt $asked2)) 'install 2: the listener quit before the wait for the app folder''s processes, which found none'
$wakeB = Wait-WakeStarted 30 @($wakeA.Id)
Check ($null -ne $wakeB) 'install 2: the wake listener was started again after the update (a new process)'
Check ($log2Text.Contains("CertiFried: started the wake listener $WakeExe (after the install)")) 'install 2: Setup log says it started the wake listener again'
Check (-not $wakeOutsideProc.HasExited) 'install 2: the certifried-wake.exe outside the app folder still runs'
Check (-not $log2Text.Contains("(pid $($wakeOutsideProc.Id))")) 'install 2: the certifried-wake.exe outside the app folder is not named in the Setup log'
try { $wakeOutsideProc.Kill() } catch { }
$null = $wakeOutsideProc.WaitForExit(10000)
Remove-Item -LiteralPath $WakeOutsideDir -Recurse -Force
Start-Sleep -Seconds 5
Check (@(Get-AppProcesses).Count -eq 0) 'install 2: app not started without /RELAUNCH=1'
Check (-not (Test-Path -LiteralPath $OldStartMenuGroup)) 'install 2: the old "CertiFried Studio (new)" Start menu group was removed' $OldStartMenuGroup
Check (Test-Path -LiteralPath (Join-Path $StartMenuGroup 'CertiFried Studio App.lnk') -PathType Leaf) 'install 2: the "CertiFried Studio App" group is there'
Check (-not ((Get-Content -LiteralPath $log2 -Raw) -match 'Restarted .*certifried-studio\.exe')) 'install 2: Setup log has no restart without /RELAUNCH=1'

# The installer's own backups (the Studio import's backup from step 1b is not one of them).
function Get-InstallerBackups {
    $pattern = '^\d{4}-\d{2}-\d{2}_\d{6}-before-' + [regex]::Escape($Version) + '(-\d+)?$'
    return @(Get-ChildItem -LiteralPath $BackupsDir -Directory -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -match $pattern })
}
$backups = @(Get-InstallerBackups)
Check ($backups.Count -eq 1) 'install 2: exactly 1 installer backup under backups\' "$($backups.Count) found"
Check (@(Get-ChildItem -LiteralPath $BackupsDir -Directory -Force).Count -eq 2) 'install 2: backups\ holds the installer backup and the Studio import backup' (@(Get-ChildItem -LiteralPath $BackupsDir -Directory -Force | ForEach-Object Name) -join ', ')
$backup = $backups[0].FullName
$pattern = '^\d{4}-\d{2}-\d{2}_\d{6}-before-' + [regex]::Escape($Version) + '(-\d+)?$'
Check ($backups[0].Name -match $pattern) 'install 2: backup folder is named <yyyy-mm-dd_hhnnss>-before-<v>' $backups[0].Name
$backupFixture = Join-Path $backup 'basic\scenes\Fixture.json'
Check (Test-Path -LiteralPath $backupFixture -PathType Leaf) 'install 2: backup holds the scene collection'
Check ([System.IO.File]::ReadAllText($backupFixture) -eq $userEditedJson) 'install 2: backup holds the pre-update (UserEdited) scene collection' ([System.IO.File]::ReadAllText($backupFixture))
foreach ($n in @('backups', 'updates')) {
    Check (-not (Test-Path -LiteralPath (Join-Path $backup $n))) "install 2: backup excludes $n\"
}
$backupBrowser = Join-Path $backup 'plugin_config\obs-browser\Default'
$backupDeep = Join-Path $backupBrowser $deepRel
Check (Test-LongFile $backupDeep) 'install 2: backup holds the obs-browser file with a path over 260 characters' "$($backupDeep.Length) characters"
Check ([System.IO.File]::ReadAllText('\\?\' + $backupDeep) -ceq $deepText) 'install 2: long-path file content backed up unchanged'
Check (Test-Path -LiteralPath (Join-Path $backupBrowser 'Network\Cookies') -PathType Leaf) 'install 2: backup holds obs-browser cookies'
foreach ($d in @('Cache', 'Code Cache', 'GPUCache', 'Service Worker\CacheStorage')) {
    Check (-not (Test-LongDir (Join-Path $backupBrowser $d))) "install 2: backup excludes obs-browser $d"
}
$backupStudio = Join-Path $backup 'studio'
foreach ($d in @('voice\models', 'voice\cuda-12.4.1', 'voice\cuda-11.8', 'logs')) {
    Check (-not (Test-Path -LiteralPath (Join-Path $backupStudio $d))) "install 2: backup excludes studio\$d (R12)"
}
foreach ($r in $studioKept) {
    Check (Test-Path -LiteralPath (Join-Path $backupStudio $r) -PathType Leaf) "install 2: backup holds studio\$r (R12 excludes only those folders)"
}
Check (Test-Path -LiteralPath $copiedFixture -PathType Leaf) 'install 2: settings kept'
Check ([System.IO.File]::ReadAllText($copiedFixture) -eq $userEditedJson) 'install 2: silent update did not re-copy OBS settings (UserEdited kept)' ([System.IO.File]::ReadAllText($copiedFixture))
$keptExes = @(Get-ChildItem -LiteralPath $InstalledDir -File -Filter '*.exe')
Check ($keptExes.Count -eq 1) 'install 2: one kept installer for one version' "$($keptExes.Count) found"
Assert-InstalledRecord 'install 2'

# ---------------------------------------------------------------- 3. backup fails: the update stops (R29)

# The relaunched app must not check GitHub for updates during the test (updater.json, written in step 1b).

# An installed file with an old timestamp shows whether Setup installed anything.
$sentinelTime = [datetime]::new(2001, 1, 1, 0, 0, 0, [DateTimeKind]::Utc)
(Get-Item -LiteralPath $AppExe).LastWriteTimeUtc = $sentinelTime

# A file the backup cannot read (open with no sharing) makes the backup fail.
$lockedPath = Join-Path $ConfigDir 'basic\locked-by-installer-test.txt'
[System.IO.File]::WriteAllText($lockedPath, 'locked')
$lock = [System.IO.File]::Open($lockedPath, 'Open', 'ReadWrite', 'None')
try {
    $log3 = Join-Path $LogDir 'cf-install-3.log'
    $code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/RELAUNCH=1', "/LOG=`"$log3`"")
}
finally {
    $lock.Dispose()
}
Check ($code -ne 0) 'install 3 (backup fails): Setup stops with a non-zero exit code' "exit code $code"
$log3Text = Get-Content -LiteralPath $log3 -Raw
Check ($log3Text.Contains('CertiFried: update stopped: the settings backup failed')) 'install 3: Setup log says the backup failed'
Check (-not $log3Text.Contains('CertiFried: setup finished')) 'install 3: Setup log has no finished marker'
Check ((Get-Item -LiteralPath $AppExe).LastWriteTimeUtc -eq $sentinelTime) 'install 3: nothing installed (installed files unchanged)'
$backups = @(Get-InstallerBackups)
Check ($backups.Count -eq 1) 'install 3: the incomplete backup was removed' "$($backups.Count) installer backups under backups\"
Check ($log3Text -match 'Restarted .*certifried-studio\.exe') 'install 3: Setup log says the app was started again'
Check (Wait-AppStarted 60) 'install 3: the installed app is running again (/RELAUNCH=1)'
Stop-App
Remove-Item -LiteralPath $lockedPath -Force
# Wake-to-open Task 6b: Setup quit the listener before it stopped, and started it again as it ended.
Check ($log3Text.Contains("CertiFried: asked the wake listener to quit (pid $($wakeB.Id))")) 'install 3: Setup asked the wake listener to quit before it stopped'
Check ($wakeB.WaitForExit(5000)) 'install 3: that wake listener has exited'
if ($RunnerFull) {
    # This Setup had the test's Full token: it quit the Limited listener (a Full token may), and does not start one.
    Check ($log3Text.Contains($NotStartedElevated)) 'install 3 (Full token): Setup did not start the wake listener again, and says why'
    Start-Sleep -Seconds 5
    Check (@(Get-Process -Name 'certifried-wake' -ErrorAction SilentlyContinue).Count -eq 0) 'install 3 (Full token): no wake listener runs'
    Remove-WakeRunValue
    Remove-LimitedTasks
}
else {
    Check ($log3Text.Contains("CertiFried: started the wake listener $WakeExe (Setup ended without finishing the install)")) 'install 3: Setup log says it started the wake listener again as it ended'
    $wakeC = Wait-WakeStarted 30 @($wakeA.Id, $wakeB.Id)
    Check ($null -ne $wakeC) 'install 3: the wake listener runs again after the stopped update'
    # The later steps run with the switch off and no listener.
    Remove-WakeRunValue
    Stop-WakeListener 'install 3'
}

# ---------------------------------------------------------------- 4. update with /RELAUNCH=1 (R29)

$log4 = Join-Path $LogDir 'cf-install-4.log'
$code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/RELAUNCH=1', "/LOG=`"$log4`"")
Check ($code -eq 0) 'install 4 (/RELAUNCH=1): exit code 0' "exit code $code"
Check ((Get-Item -LiteralPath $AppExe).LastWriteTimeUtc -ne $sentinelTime) 'install 4: files installed'
$backups = @(Get-InstallerBackups)
Check ($backups.Count -eq 2) 'install 4: a second backup' "$($backups.Count) installer backups under backups\"
Check (Test-Path -LiteralPath $importBackups[0].FullName -PathType Container) 'install 4: the Studio import backup is kept (keep-5 pruning)'
$log4Text = Get-Content -LiteralPath $log4 -Raw
Check ($log4Text -match 'Restarted .*certifried-studio\.exe') 'install 4: Setup log says the app was started again'
Check ($log4Text.Contains("CertiFried: setup finished: installed $Version")) 'install 4: Setup log has the finished marker before the restart'
Check ($log4Text.IndexOf('CertiFried: setup finished') -lt $log4Text.IndexOf('Restarted ')) 'install 4: finished marker is logged before the app is restarted'
Check (Wait-AppStarted 60) 'install 4: the app is running again after the update'
Stop-App
Assert-InstalledRecord 'install 4'

# ---------------------------------------------------------------- 4b. Setup waits for the app's processes (Task 2.15)

# Dummies are copies of Windows' ping.exe that end by themselves (ping -n <seconds> 127.0.0.1). One runs from the app
# folder; the others have the same names but run from outside it: from "CertiFried Studio App2" next to it (same name
# start) and from another folder (certifried-studio.exe). Setup waits only for the one inside.
$Ping = Join-Path $env:SystemRoot 'System32\PING.EXE'
$WaitDummy = Join-Path $AppDir 'bin\64bit\cf-wait-dummy.exe'
$SiblingDir = $AppDir.TrimEnd('\') + '2'
$SiblingDummy = Join-Path $SiblingDir 'bin\64bit\cf-wait-dummy.exe'
$OtherDir = Join-Path $LogDir 'cf-wait-outside'
$OtherDummy = Join-Path $OtherDir 'certifried-studio.exe'
Check (-not (Test-Path -LiteralPath $SiblingDir)) 'precondition: no folder named like the app folder plus "2"' $SiblingDir
foreach ($f in @($WaitDummy, $SiblingDummy, $OtherDummy)) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $f) | Out-Null
    Copy-Item -LiteralPath $Ping -Destination $f -Force
}
$script:WaitDummies = @()
function Start-WaitDummy([string] $Exe, [int] $Seconds) {
    $p = Start-Process -FilePath $Exe -ArgumentList @('-n', [string]($Seconds + 1), '127.0.0.1') -WindowStyle Hidden -PassThru
    $null = $p.Handle
    $script:WaitDummies += $p
    return $p
}

$sibling = Start-WaitDummy $SiblingDummy 120
$other = Start-WaitDummy $OtherDummy 120
$inside = Start-WaitDummy $WaitDummy 8
Start-Sleep -Milliseconds 500
$log4b = Join-Path $LogDir 'cf-install-4b.log'
$code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$log4b`"")
Check ($code -eq 0) 'install 4b (app still closing): exit code 0' "exit code $code"
$log4bText = Get-Content -LiteralPath $log4b -Raw
Check ($log4bText.Contains('CertiFried: waiting up to 60 s for 1 process(es) running from')) 'install 4b: Setup logs the start of the wait for the 1 process in the app folder'
Check ($log4bText.Contains("CertiFried: still running from the app folder: cf-wait-dummy.exe (pid $($inside.Id))")) 'install 4b: Setup logs the running process (name and pid)'
$m = [regex]::Match($log4bText, "CertiFried: the app's processes exited; waited (\d+)\.(\d) s")
Check $m.Success 'install 4b: Setup logs the outcome and the time waited'
$waited = [int]$m.Groups[1].Value + [int]$m.Groups[2].Value / 10
Check ($waited -ge 3) 'install 4b: Setup waited for the process to exit' "$waited s"
$backingUp = $log4bText.IndexOf('Backing up ')
Check (($backingUp -gt $m.Index)) 'install 4b: the settings backup starts after the wait'
Check ($log4bText.Contains("CertiFried: setup finished: installed $Version")) 'install 4b: Setup finished the install'
Check (-not $log4bText.Contains("(pid $($sibling.Id))") -and -not $log4bText.Contains("(pid $($other.Id))")) 'install 4b: processes of the same names outside the app folder are not waited for'
Check ((-not $sibling.HasExited) -and (-not $other.HasExited)) 'install 4b: the processes outside the app folder were still running when Setup finished'
Check (@(Get-InstallerBackups).Count -eq 3) 'install 4b: a third backup' "$(@(Get-InstallerBackups).Count) installer backups under backups\"

# ---------------------------------------------------------------- 4c. the app does not exit within 60 s (Task 2.15)

# The update stops the way a failed backup does: nothing changed, the updater's marker logged, the app started again.
(Get-Item -LiteralPath $AppExe).LastWriteTimeUtc = $sentinelTime
$fixtureBefore = (Get-FileHash -LiteralPath $copiedFixture -Algorithm SHA256).Hash
$stuck = Start-WaitDummy $WaitDummy 80
Start-Sleep -Milliseconds 500
$log4c = Join-Path $LogDir 'cf-install-4c.log'
$sw = [System.Diagnostics.Stopwatch]::StartNew()
$code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/RELAUNCH=1', "/LOG=`"$log4c`"")
$sw.Stop()
Check ($code -ne 0) 'install 4c (app does not exit): Setup stops with a non-zero exit code' "exit code $code"
Check (-not $stuck.HasExited) 'install 4c: Setup did not end the process'
Check ($sw.ElapsedMilliseconds -ge 59000) 'install 4c: Setup waited the full 60 s first' "$($sw.ElapsedMilliseconds) ms"
$log4cText = Get-Content -LiteralPath $log4c -Raw
Check ($log4cText -match "CertiFried: still running from .+ after 6\d\.\d s: cf-wait-dummy\.exe \(pid $($stuck.Id)\)") 'install 4c: Setup logs what was still running at the time-out'
Check ($log4cText.Contains("CertiFried: update stopped: the app's processes did not exit within 60 s")) 'install 4c: Setup logs why the update stopped'
Check ($log4cText.Contains('CertiFried: update stopped: the settings backup failed')) "install 4c: Setup logs the updater's stop marker"
Check (-not $log4cText.Contains('CertiFried: setup finished')) 'install 4c: Setup log has no finished marker'
Check (-not $log4cText.Contains('Backing up ')) 'install 4c: no backup was started'
Check ((Get-Item -LiteralPath $AppExe).LastWriteTimeUtc -eq $sentinelTime) 'install 4c: nothing installed (installed files unchanged)'
Check ((Get-FileHash -LiteralPath $copiedFixture -Algorithm SHA256).Hash -eq $fixtureBefore) 'install 4c: settings unchanged'
Check (@(Get-InstallerBackups).Count -eq 3) 'install 4c: no new backup' "$(@(Get-InstallerBackups).Count) installer backups under backups\"
Check ($log4cText -match 'Restarted .*certifried-studio\.exe') 'install 4c: Setup log says the app was started again'
Check (Wait-AppStarted 60) 'install 4c: the installed app is running again (/RELAUNCH=1)'
Stop-App

# Every dummy ends by itself; then the test's files go.
foreach ($p in $script:WaitDummies) { $null = $p.WaitForExit(120000) }
Check (@($script:WaitDummies | Where-Object { -not $_.HasExited }).Count -eq 0) 'install 4c: every dummy process ended by itself'
Remove-Item -LiteralPath $WaitDummy -Force
Remove-Item -LiteralPath $SiblingDir -Recurse -Force
Remove-Item -LiteralPath $OtherDir -Recurse -Force

# ---------------------------------------------------------------- 4d. other programs and milestone backups (final review I4, I5)

# A dummy "other program" maps the virtual camera's DLL the way a program that listed cameras does (an image section, so
# Windows refuses to delete or overwrite the file while it runs). LOAD_LIBRARY_AS_IMAGE_RESOURCE runs none of its code.
$VcDll = Join-Path $AppDir 'core\win-dshow\data\obs-virtualcam-module64.dll'
Check (Test-Path -LiteralPath $VcDll -PathType Leaf) 'install 4d: the virtual camera DLL is installed' $VcDll
$VcOriginal = Join-Path $LogDir 'cf-vc-original.dll'
Copy-Item -LiteralPath $VcDll -Destination $VcOriginal -Force
$VcHash = (Get-FileHash -LiteralPath $VcDll -Algorithm SHA256).Hash
$HoldScript = Join-Path $LogDir 'cf-hold-dll.ps1'
Set-Content -LiteralPath $HoldScript -Encoding utf8 -Value @'
param([string] $Path, [string] $Ready)
Add-Type -Namespace CfInstallerTest -Name Kernel32 -MemberDefinition '[DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)] public static extern System.IntPtr LoadLibraryExW(string f, System.IntPtr h, uint flags);'
$h = [CfInstallerTest.Kernel32]::LoadLibraryExW($Path, [IntPtr]::Zero, 0x20)
if ($h -eq [IntPtr]::Zero) { exit 3 }
Set-Content -LiteralPath $Ready -Value $PID
Start-Sleep -Seconds 600
'@
function Start-DllHolder([string] $Path) {
    $ready = Join-Path $LogDir ("cf-hold-ready-" + [guid]::NewGuid().ToString('N') + '.txt')
    # One quoted string: Start-Process joins an argument array with spaces and quotes nothing, and the app folder's
    # path has spaces ("CertiFried Studio App").
    $holdArgs = '-NoProfile -File "{0}" -Path "{1}" -Ready "{2}"' -f $HoldScript, $Path, $ready
    $p = Start-Process -FilePath (Get-Process -Id $PID).Path -ArgumentList $holdArgs -WindowStyle Hidden -PassThru
    $null = $p.Handle
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    $holderPid = 0
    while ($holderPid -eq 0 -and [DateTime]::UtcNow -lt $deadline) {
        if (Test-Path -LiteralPath $ready) { $holderPid = [int]((Get-Content -LiteralPath $ready -Raw) -replace '\s', '') }
        else { Start-Sleep -Milliseconds 200 }
    }
    Check ($holderPid -gt 0) 'install 4d: the dummy program holds the virtual camera DLL' "launcher exited: $($p.HasExited)"
    # The process that holds the DLL is the one that wrote its own id (a packaged pwsh may run under another process).
    $holder = Get-Process -Id $holderPid
    $null = $holder.Handle
    $locked = $false
    try { $s = [System.IO.File]::Open($Path, 'Open', 'ReadWrite', 'None'); $s.Close() } catch { $locked = $true }
    Check $locked 'install 4d: the held DLL cannot be opened for writing'
    return $holder
}
function Stop-DllHolder([System.Diagnostics.Process] $P) {
    if (-not $P.HasExited) { Stop-Process -Id $P.Id -Force; $null = $P.WaitForExit(10000) }
}
$VcKeptLine = 'is in use by another program, so the installed copy is kept'

# Milestone backups (I5), older than every version backup, and six old version backups: after the next install the
# newest five version/first-run backups remain and every milestone backup stays.
$Milestones = @('2020-01-01_000000-before-veyra-source', '2020-01-01_000001-before-some-other-change')
$OldVersions = 1..6 | ForEach-Object { "2020-01-0$($_)_120000-before-33.0.3-cf.$_" }
foreach ($n in $Milestones + $OldVersions) { Write-Utf8 (Join-Path $BackupsDir "$n\user.ini") 'old' }
function Get-PrunableBackups {
    @(Get-ChildItem -LiteralPath $BackupsDir -Directory -Force | Where-Object { $_.Name -match '^\d{4}-\d{2}-\d{2}_\d{6}-before-(\d{1,9}\.\d{1,9}\.\d{1,9}-cf\.\d{1,9}|first-run)(-\d{1,9})?$' })
}

# 1. Same version, held: the update runs, the program keeps running, the DLL is kept (it is identical anyway).
$holder = Start-DllHolder $VcDll
$log4d1 = Join-Path $LogDir 'cf-install-4d1.log'
$code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$log4d1`"")
$log4d1Text = Get-Content -LiteralPath $log4d1 -Raw
Check ($code -eq 0) 'install 4d (DLL held, same version): exit code 0' "exit code $code"
Check ($log4d1Text.Contains("CertiFried: setup finished: installed $Version")) 'install 4d (same version): Setup finished the install'
Check (-not $holder.HasExited) 'install 4d (same version): Setup did not close the program that holds the DLL'
Check (-not $log4d1Text.Contains('Shutting down applications')) 'install 4d (same version): Setup asked no program to close'
Check ((Get-FileHash -LiteralPath $VcDll -Algorithm SHA256).Hash -eq $VcHash) 'install 4d (same version): the DLL is unchanged'
Check ($log4d1Text.Contains($VcKeptLine)) 'install 4d (same version): Setup logs that the held DLL is kept'
Stop-DllHolder $holder

# I5: the milestone backups and the Studio import backup survived that install's pruning; five prunable ones remain.
foreach ($n in $Milestones) {
    Check (Test-Path -LiteralPath (Join-Path $BackupsDir "$n\user.ini") -PathType Leaf) "install 4d: the milestone backup $n is kept"
}
Check (Test-Path -LiteralPath $importBackups[0].FullName -PathType Container) 'install 4d: the Studio import backup is kept'
$prunable = @(Get-PrunableBackups)
Check ($prunable.Count -eq 5) 'install 4d: the newest 5 version backups remain' (($prunable | ForEach-Object Name) -join ', ')
foreach ($n in $OldVersions[0..4]) {
    Check (-not (Test-Path -LiteralPath (Join-Path $BackupsDir $n))) "install 4d: the old version backup $n was pruned"
}

# 2. An older version, held: the update still succeeds, the program keeps running, the older DLL is kept for later.
Copy-Item -LiteralPath (Join-Path $env:SystemRoot 'System32\version.dll') -Destination $VcDll -Force
$olderHash = (Get-FileHash -LiteralPath $VcDll -Algorithm SHA256).Hash
$holder = Start-DllHolder $VcDll
$log4d2 = Join-Path $LogDir 'cf-install-4d2.log'
$code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$log4d2`"")
$log4d2Text = Get-Content -LiteralPath $log4d2 -Raw
Check ($code -eq 0) 'install 4d (DLL held, older version): exit code 0' "exit code $code"
Check ($log4d2Text.Contains("CertiFried: setup finished: installed $Version")) 'install 4d (older version): Setup finished the install'
Check (-not $holder.HasExited) 'install 4d (older version): Setup did not close the program that holds the DLL'
Check ($log4d2Text.Contains($VcKeptLine)) 'install 4d (older version): Setup logs that the held DLL is kept'
Check ((Get-FileHash -LiteralPath $VcDll -Algorithm SHA256).Hash -eq $olderHash) 'install 4d (older version): the held DLL was left in place'
Stop-DllHolder $holder

# 3. The same older DLL, free: Setup's version check replaces it with the packaged one.
$log4d3 = Join-Path $LogDir 'cf-install-4d3.log'
$code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$log4d3`"")
Check ($code -eq 0) 'install 4d (older version, free): exit code 0' "exit code $code"
Check ((Get-FileHash -LiteralPath $VcDll -Algorithm SHA256).Hash -eq $VcHash) 'install 4d (older version, free): the packaged DLL replaced the older one'
Check (-not (Get-Content -LiteralPath $log4d3 -Raw).Contains($VcKeptLine)) 'install 4d (older version, free): nothing was kept'
foreach ($n in $Milestones) {
    Check (Test-Path -LiteralPath (Join-Path $BackupsDir $n) -PathType Container) "install 4d: the milestone backup $n is still kept after more updates"
}
Check (@(Get-PrunableBackups).Count -eq 5) 'install 4d: still 5 version backups after more updates' "$(@(Get-PrunableBackups).Count)"
Check (@(Get-AppProcesses).Count -eq 0) 'install 4d: app not started without /RELAUNCH=1'
Copy-Item -LiteralPath $VcOriginal -Destination $VcDll -Force
Remove-Item -LiteralPath $VcOriginal, $HoldScript -Force
Get-ChildItem -LiteralPath $LogDir -Filter 'cf-hold-ready-*.txt' | Remove-Item -Force

# ---------------------------------------------------------------- 5. copy OBS settings again (fix round M3)

# A collection that exists only in CertiFried Studio's folder must not be rewritten, even if it
# loads a script from OBS Studio's scripts folder; the collections copied from OBS Studio are.
$ownOnly = Join-Path $ConfigDir 'basic\scenes\OwnOnly.json'
$ownOnlyText = "{`n    `"name`": `"OwnOnly`",`n    `"modules`": {`n        `"scripts-tool`": [`n" +
    "            {`n                `"path`": `"$obsScriptPath`",`n                `"settings`": {}`n            }`n" +
    "        ]`n    }`n}"
Write-Utf8 $ownOnly $ownOnlyText
$ownOnlyHash = (Get-FileHash -LiteralPath $ownOnly -Algorithm SHA256).Hash
$code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/TASKS="copyobs"', "/LOG=`"$(Join-Path $LogDir 'cf-install-5.log')`"")
Check ($code -eq 0) 'install 5 (copyobs again): exit code 0' "exit code $code"
Check ((Get-FileHash -LiteralPath $ownOnly -Algorithm SHA256).Hash -eq $ownOnlyHash) 'install 5: a collection not copied from OBS Studio is not rewritten'
$scenes = [System.IO.File]::ReadAllText($copiedScriptsJson, [System.Text.Encoding]::UTF8) | ConvertFrom-Json
Check (@($scenes.modules.'scripts-tool')[0].path -ceq $copiedScriptPath) 'install 5: the re-copied collection points at the copied scripts again'
Check (@(Get-AppProcesses).Count -eq 0) 'install 5: app not started without /RELAUNCH=1'

# ---------------------------------------------------------------- 5b. first run on a fresh profile: the wizard (Task 4.1)

# The settings folder goes aside, so the next start is a first run (no user.ini, no global.ini); it comes back after.
$SavedConfigDir = "$ConfigDir.before-wizard"
Check (-not (Test-Path -LiteralPath $SavedConfigDir)) 'wizard: no folder in the way of the moved settings' $SavedConfigDir
Rename-Item -LiteralPath $ConfigDir -NewName (Split-Path -Leaf $SavedConfigDir)
Write-Utf8 $updaterJson ('{"channel":"stable","lastCheck":' + [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() + '}')

# A made-up OBS Studio program folder with one third-party plugin (an OBS module: a renamed copy of the app's own
# performance-guard.dll, never loaded from there) and its data, and a plugin folder of the test's own.
$FakeObsDir = Join-Path $LogDir 'cf-fake-obs-studio'
$PluginTarget = Join-Path $LogDir 'cf-plugin-target'
foreach ($d in @($FakeObsDir, $PluginTarget)) { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force } }
Write-Utf8 (Join-Path $FakeObsDir 'bin\64bit\obs64.exe') 'not run'
$fixturePlugin = Join-Path $FakeObsDir 'obs-plugins\64bit\cf-fixture.dll'
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $fixturePlugin) | Out-Null
Copy-Item -LiteralPath (Join-Path $AppDir 'obs-plugins\64bit\performance-guard.dll') -Destination $fixturePlugin
Write-Utf8 (Join-Path $FakeObsDir 'data\obs-plugins\cf-fixture\locale\en-US.ini') 'Fixture="Fixture"'

$env:CF_SMOKE_WIZARD = 'accept-all'
$env:CF_SMOKE_OBS_PROGRAM_DIR = $FakeObsDir
$env:CF_SMOKE_PLUGIN_TARGET = $PluginTarget
$env:CF_SMOKE_PLUGIN_UNELEVATED = 'denied'
$wizardStart = Get-Date
try {
    $first = Start-Process -FilePath $AppExe -WorkingDirectory (Split-Path -Parent $AppExe) -PassThru
    $null = $first.Handle
} finally {
    foreach ($n in @('CF_SMOKE_WIZARD', 'CF_SMOKE_OBS_PROGRAM_DIR', 'CF_SMOKE_PLUGIN_TARGET', 'CF_SMOKE_PLUGIN_UNELEVATED')) {
        Remove-Item -Path "Env:$n" -ErrorAction SilentlyContinue
    }
}
function Get-WizardLog { return ((Get-ChildItem -LiteralPath (Join-Path $ConfigDir 'logs') -File -Filter '*.txt' -ErrorAction SilentlyContinue | Sort-Object Name | ForEach-Object { Get-Content -LiteralPath $_.FullName -Raw }) -join "`n") }
# Finish asks for OBS's own restart: the first process ends after applying the plan, and a new one starts.
$restarted = $first.WaitForExit(300000)
Check $restarted 'wizard: the app closes by itself after the wizard (OBS restart)' (Get-WizardLog | Select-String -Pattern 'first run' | Out-String)
Check ($first.ExitCode -eq 0) 'wizard: the first process exits with code 0' "exit code $($first.ExitCode)"
Check (Wait-AppStarted 60) 'wizard: the app started again (OBS restart)'
$deadline = (Get-Date).AddSeconds(120)
while ((Get-Date) -lt $deadline -and -not (Get-WizardLog).Contains('[certifried-bridge] first run: done')) { Start-Sleep -Milliseconds 500 }
$wizLog = Get-WizardLog
# For the CI log: what the bridge said about the first run (fixed texts and counts only).
Write-Host (($wizLog -split "`n" | Where-Object { $_ -match '\[certifried-bridge\] first run' }) -join "`n")
Check ($wizLog.Contains('[certifried-bridge] first run: the wizard opened (first run; OBS Studio settings found, 1 plugin(s) offered')) 'wizard: it opened on the first run, with OBS Studio found and the fixture plugin offered'
Check ($wizLog -match '\[certifried-bridge\] first run: backup \d{4}-\d{2}-\d{2}_\d{6}-before-first-run made') 'wizard: a backup <stamp>-before-first-run was made first'
$fwBackups = @(Get-ChildItem -LiteralPath $BackupsDir -Directory -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{4}-\d{2}-\d{2}_\d{6}-before-first-run(-\d+)?$' })
Check ($fwBackups.Count -eq 1) 'wizard: one <stamp>-before-first-run backup' "$($fwBackups.Count) found"
Check ($wizLog.Contains("[certifried-bridge] first run: Studio import state 'done'")) 'wizard: import.electron says the Studio import is done'
Check ($wizLog.Contains('[certifried-bridge] first run: test switch: the unelevated plugin copy reports access denied')) 'wizard: the unelevated plugin copy was made to report access denied'
Check ($wizLog.Contains('[certifried-bridge] first run: elevated plugin copy: copied, 1 of 1 copied')) 'wizard: the elevated helper copied the plugin'
$copiedPlugin = Join-Path $PluginTarget 'cf-fixture\bin\64bit\cf-fixture.dll'
Check ((Test-Path -LiteralPath $copiedPlugin -PathType Leaf) -and ((Get-FileHash -LiteralPath $copiedPlugin).Hash -eq (Get-FileHash -LiteralPath $fixturePlugin).Hash)) 'wizard: the plugin is in <plugins>\cf-fixture\bin\64bit' $copiedPlugin
Check (Test-Path -LiteralPath (Join-Path $PluginTarget 'cf-fixture\data\locale\en-US.ini') -PathType Leaf) 'wizard: the plugin data is in <plugins>\cf-fixture\data'
Check ($wizLog.Contains('[certifried-bridge] first run: plan saved (copy yes, apply tier yes, hybrid MP4 yes); restarting')) 'wizard: every page said yes'
Check ($wizLog.Contains('[certifried-bridge] first run: the plan was applied (OBS Studio settings copied)')) 'wizard: the plan was applied at the close'
Check ([System.IO.File]::ReadAllText($copiedFixture) -eq $fixtureJson) 'wizard: the OBS scene collection was copied'
$scenes = [System.IO.File]::ReadAllText($copiedScriptsJson, [System.Text.Encoding]::UTF8) | ConvertFrom-Json
Check (@($scenes.modules.'scripts-tool')[0].path -ceq $copiedScriptPath) 'wizard: the copied collection points at the copied scripts (the installer''s rule)'
Check (@($scenes.modules.'scripts-tool')[1].path -ceq $otherScriptPath) 'wizard: a script path elsewhere is unchanged'
Check ([System.IO.File]::ReadAllText($copiedScript) -ceq $scriptText) 'wizard: scripts\ copied'
$profileIni = [System.IO.File]::ReadAllText((Join-Path $ConfigDir 'basic\profiles\Fixture\basic.ini'))
Check ($profileIni -match '(?m)^RecFormat2=hybrid_mp4\r?$') 'wizard: the copied profile records to hybrid MP4' $profileIni
Check ($profileIni -match '(?m)^StreamEncoder=(x264|nvenc|amd|qsv)\r?$') 'wizard: the tier''s stream encoder is in the copied profile' $profileIni
# Task 4.4a (controller ruling): an imported profile keeps its canvas; the tier sets the output (never larger than the
# canvas: the tier's 1280x720 or 1920x1080 inside 2560x1440), the frame rate, the encoder and the bitrate.
Check ($profileIni -match '(?m)^BaseCX=2560\r?$' -and $profileIni -match '(?m)^BaseCY=1440\r?$') 'wizard: the copied profile keeps its 2560x1440 canvas' $profileIni
Check (($profileIni -match '(?m)^OutputCX=1280\r?$' -and $profileIni -match '(?m)^OutputCY=720\r?$') -or ($profileIni -match '(?m)^OutputCX=1920\r?$' -and $profileIni -match '(?m)^OutputCY=1080\r?$')) 'wizard: the tier''s output is in the copied profile' $profileIni
Check ($wizLog -match '\[certifried-bridge\] first run: Its canvas stays 2560x1440, so your scenes keep their layout; the output \(what you stream and record\) is now (1280x720|1920x1080)\.') 'wizard: the summary says the canvas stayed and names the output'
# Task 4.4a (fix round 1, review I2): the restart closed the first process while the browsers of two tabbed test docks
# were still queued on CEF's thread (CEF kept busy for 3 s, no wait before the restart). Only the close's barrier
# protects that; without it the app crashes (checked locally, task-4.4a-report.md fix round 1).
$firstLogFile = @(Get-ChildItem -LiteralPath (Join-Path $ConfigDir 'logs') -File -Filter '*.txt' | Sort-Object Name)[0]
$firstLog = Get-Content -LiteralPath $firstLogFile.FullName -Raw
Check ($firstLog.Contains("[certifried-bridge] first run: test: 2 browser dock(s) opened on a page that never answers while CEF's thread was busy (busy yes, tabbed yes); restarting without waiting")) 'wizard: two tabbed test docks opened while CEF''s thread was busy'
$pendingMatch = [regex]::Match($firstLog, "\[certifried-bridge\] first run: test: (\d+) browser dock\(s\) still waiting on CEF's thread as the close begins")
Check ($pendingMatch.Success -and [int]$pendingMatch.Groups[1].Value -ge 1) 'wizard: the close began while a test dock''s browser was still queued on CEF''s thread' $(if ($pendingMatch.Success) { $pendingMatch.Value } else { 'no such line' })
Check ($firstLog -match '\[certifried-bridge\] browser docks at the close: settled \(\d+ round\(s\), \d+ browser widget\(s\)\)') 'wizard: the close waited until every queued browser was made before removing the docks'
Check ($firstLog.Contains('Number of memory leaks:')) 'wizard: the first process reached the end of its shutdown (no crash at the close)'
$wizCrashes = @(Get-ChildItem -LiteralPath (Join-Path $ConfigDir 'crashes') -File -ErrorAction SilentlyContinue)
Check ($wizCrashes.Count -eq 0) 'wizard: no crash report' (($wizCrashes | ForEach-Object Name) -join ', ')
$wizDumps = @(Get-ChildItem -LiteralPath (Join-Path $env:LOCALAPPDATA 'CrashDumps') -File -Filter 'certifried-studio.exe*.dmp' -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -ge $wizardStart })
Check ($wizDumps.Count -eq 0) 'wizard: no Windows crash dump of the app' (($wizDumps | ForEach-Object Name) -join ', ')
Check ($wizLog.Contains('[certifried-bridge] first run: the browser dock profile was copied')) 'wizard: the browser dock profile was copied at the restart'
$wizBrowser = Join-Path $ConfigDir 'plugin_config\obs-browser\Default'
Check (Test-Path -LiteralPath (Join-Path $wizBrowser 'Local Storage\leveldb\000003.log') -PathType Leaf) 'wizard: obs-browser Local Storage copied'
Check ($wizLog.Contains('[certifried-bridge] first run: done')) 'wizard: the summary was shown once'
Check (Test-Path -LiteralPath $WizardDoneMark -PathType Leaf) 'wizard: marked done, so it does not open by itself again'
# Fix round 1: OBS Studio's user.ini (its dock layout has no CertiFried docks) replaced the app's, so the restart places
# the Studio dock again as on a first start: shown, floating over the main window (once per session here: 2).
Check ($wizLog.Contains('[certifried-bridge] first run: the CertiFried docks are placed again at the next start')) 'wizard: the docks'' places were forgotten with the copied dock layout'
$studioDockShown = ([regex]::Matches($wizLog, [regex]::Escape('first start with the Studio dock: shown as a window over the main window'))).Count
Check ($studioDockShown -eq 2) 'wizard: the Studio dock is shown again after the restart' "$studioDockShown time(s)"
Check (-not (Test-Path -LiteralPath (Join-Path $ConfigDir 'plugin_config\certifried-bridge\first-run.json'))) 'wizard: nothing is left for a later start'
Check (((Get-TreeHashes $ObsDir) -join "`n") -ceq $obsBefore) 'wizard: %APPDATA%\obs-studio is byte-identical'
Check (((Get-TreeHashes $ElectronConfigDir) -join "`n") -ceq $electronConfigBefore) 'wizard: %APPDATA%\CertiFried Studio is byte-identical'

$app = @(Get-AppProcesses)[0]
$closePosted = Close-AppMainWindow $app
$exited = $app.WaitForExit(60000)
if (-not $exited) { Write-Host "WM_CLOSE posted to the main window: $closePosted"; Write-AppState $app; Stop-App }
Check $exited 'wizard: the restarted app exits when its window is closed'
# The restarted app's own browser makes its own cache (Chromium's data_0 is binary); OBS Studio's ('cache') never came.
$wizCache = Join-Path $wizBrowser 'Cache\Cache_Data\data_0'
$wizCacheText = if (Test-Path -LiteralPath $wizCache -PathType Leaf) { [System.IO.File]::ReadAllText($wizCache) } else { '' }
Check ($wizCacheText -cne 'cache') 'wizard: obs-browser cache not copied from OBS Studio'
$left = @(Get-EngineProcesses)
$sw = [System.Diagnostics.Stopwatch]::StartNew()
while ($left.Count -gt 0 -and $sw.ElapsedMilliseconds -lt 10000) { Start-Sleep -Milliseconds 250; $left = @(Get-EngineProcesses) }
Stop-App
Remove-Item -LiteralPath $ConfigDir -Recurse -Force
Rename-Item -LiteralPath $SavedConfigDir -NewName (Split-Path -Leaf $ConfigDir)
Remove-Item -LiteralPath $PluginTarget -Recurse -Force

# ---------------------------------------------------------------- 5c. after Setup's OBS copy: the wizard once (ruling C1)

# The settings folder Setup filled (step 1, again in step 5) with the wizard not done: it opens by itself once, without
# the OBS copy. The plain accept-all run (review I2): the plugin folder is writable, so the plugin is copied as the
# user at Finish and the elevated helper is never offered.
Check (Test-Path -LiteralPath $SetupCopiedMark -PathType Leaf) 'after Setup: the settings folder has Setup''s mark'
Remove-Item -LiteralPath $WizardDoneMark -Force
$PluginTarget2 = Join-Path $LogDir 'cf-plugin-target-2'
if (Test-Path -LiteralPath $PluginTarget2) { Remove-Item -LiteralPath $PluginTarget2 -Recurse -Force }
$fixtureProfile = Join-Path $ConfigDir 'basic\profiles\Fixture\basic.ini'
Check ([System.IO.File]::ReadAllText($fixtureProfile) -match '(?m)^RecFormat2=mp4\r?$') 'after Setup: the app''s profile records to plain MP4 before the wizard'
# Steps 2 to 4c ended the app with Stop-App (killed), which leaves OBS's unclean-shutdown mark: this start would ask about
# Safe Mode first and wait. A real first start after Setup has none, so the marks of those killed runs go.
$sentinelDir = Join-Path $ConfigDir '.sentinel'
if (Test-Path -LiteralPath $sentinelDir) { Get-ChildItem -LiteralPath $sentinelDir -File -Force | Remove-Item -Force }
$logsBefore = @(Get-ChildItem -LiteralPath (Join-Path $ConfigDir 'logs') -File -Filter '*.txt' -ErrorAction SilentlyContinue | ForEach-Object Name)
function Get-NewLog {
    return ((Get-ChildItem -LiteralPath (Join-Path $ConfigDir 'logs') -File -Filter '*.txt' -ErrorAction SilentlyContinue |
        Where-Object { $logsBefore -notcontains $_.Name } | Sort-Object Name | ForEach-Object { Get-Content -LiteralPath $_.FullName -Raw }) -join "`n")
}
$env:CF_SMOKE_WIZARD = 'accept-all'
$env:CF_SMOKE_OBS_PROGRAM_DIR = $FakeObsDir
$env:CF_SMOKE_PLUGIN_TARGET = $PluginTarget2
try {
    $first = Start-Process -FilePath $AppExe -WorkingDirectory (Split-Path -Parent $AppExe) -PassThru
    $null = $first.Handle
} finally {
    foreach ($n in @('CF_SMOKE_WIZARD', 'CF_SMOKE_OBS_PROGRAM_DIR', 'CF_SMOKE_PLUGIN_TARGET')) {
        Remove-Item -Path "Env:$n" -ErrorAction SilentlyContinue
    }
}
$restarted = $first.WaitForExit(300000)
if (-not $restarted) { Write-Host ((Get-NewLog -split "`n" | Select-Object -Last 40) -join "`n") }
Check $restarted 'after Setup: the app closes by itself after the wizard (OBS restart)'
Check (Wait-AppStarted 60) 'after Setup: the app started again'
$deadline = (Get-Date).AddSeconds(120)
while ((Get-Date) -lt $deadline -and -not (Get-NewLog).Contains('[certifried-bridge] first run: done')) { Start-Sleep -Milliseconds 500 }
$c1Log = Get-NewLog
Write-Host (($c1Log -split "`n" | Where-Object { $_ -match '\[certifried-bridge\] first run' }) -join "`n")
Check ($c1Log.Contains("[certifried-bridge] first run: the wizard opened (after Setup copied OBS Studio's settings; OBS Studio settings found, 1 plugin(s) offered, plugin folder writable or not needed)")) 'after Setup: the wizard opened once by itself, plugin folder writable'
Check (-not $c1Log.Contains('elevated plugin copy') -and -not $c1Log.Contains('test switch')) 'after Setup: accept-all never takes the elevated helper'
Check ($c1Log.Contains('[certifried-bridge] first run: 1 plugin(s) copied, 0 already there, 0 failed')) 'after Setup: the plugin was copied as the user at Finish'
$copiedPlugin2 = Join-Path $PluginTarget2 'cf-fixture\bin\64bit\cf-fixture.dll'
Check ((Test-Path -LiteralPath $copiedPlugin2 -PathType Leaf) -and ((Get-FileHash -LiteralPath $copiedPlugin2).Hash -eq (Get-FileHash -LiteralPath $fixturePlugin).Hash)) 'after Setup: the plugin is in <plugins>\cf-fixture\bin\64bit' $copiedPlugin2
Check ($c1Log.Contains('[certifried-bridge] first run: plan saved (copy no, apply tier yes, hybrid MP4 yes); restarting')) 'after Setup: no OBS copy, the tier and hybrid MP4 offered and taken'
Check ($c1Log.Contains('[certifried-bridge] first run: the plan was applied (OBS Studio settings not copied)')) 'after Setup: the plan was applied at the close'
$c1Profile = [System.IO.File]::ReadAllText($fixtureProfile)
Check ($c1Profile -match '(?m)^RecFormat2=hybrid_mp4\r?$') 'after Setup: the app''s profile now records to hybrid MP4' $c1Profile
Check ($c1Profile -match '(?m)^StreamEncoder=(x264|nvenc|amd|qsv)\r?$') 'after Setup: the tier''s stream encoder is in the profile' $c1Profile
Check ($c1Profile -match '(?m)^BaseCX=2560\r?$' -and $c1Profile -match '(?m)^BaseCY=1440\r?$') 'after Setup: the profile Setup copied keeps its 2560x1440 canvas (Task 4.4a)' $c1Profile
Check (($c1Profile -match '(?m)^OutputCX=1280\r?$' -and $c1Profile -match '(?m)^OutputCY=720\r?$') -or ($c1Profile -match '(?m)^OutputCX=1920\r?$' -and $c1Profile -match '(?m)^OutputCY=1080\r?$')) 'after Setup: the tier''s output is in the profile' $c1Profile
Check ($c1Log.Contains('[certifried-bridge] first run: done')) 'after Setup: the summary was shown once'
Check (Test-Path -LiteralPath $WizardDoneMark -PathType Leaf) 'after Setup: marked done'
Check (((Get-TreeHashes $ObsDir) -join "`n") -ceq $obsBefore) 'after Setup: %APPDATA%\obs-studio is byte-identical'
$app = @(Get-AppProcesses)[0]
$closePosted = Close-AppMainWindow $app
$exited = $app.WaitForExit(60000)
if (-not $exited) { Write-Host "WM_CLOSE posted to the main window: $closePosted"; Write-AppState $app; Stop-App }
Check $exited 'after Setup: the restarted app exits when its window is closed'
Stop-App
Remove-Item -LiteralPath $FakeObsDir -Recurse -Force
Remove-Item -LiteralPath $PluginTarget2 -Recurse -Force

# ---------------------------------------------------------------- 6. uninstall

# Task 4.3: "Remove my settings" off (a silent uninstall without /REMOVESETTINGS=1): the settings folder is kept,
# byte-identical.
$configBeforeUninstall = (Get-TreeHashes $ConfigDir) -join "`n"
Check ($configBeforeUninstall -ne '') 'uninstall: the settings folder has files before the uninstall'
$uninstaller = @(Get-ChildItem -LiteralPath $AppDir -File -Filter 'unins*.exe' | Sort-Object Name)
Check ($uninstaller.Count -ge 1) 'uninstall: uninstaller exists' $AppDir
# Wake-to-open Task 6b: the listener's switch is on and it runs; the uninstall quits it and removes the Run value.
Set-WakeRunValue
$wakeU = Start-WakeListener 'uninstall'
$uninstallLog = Join-Path $LogDir 'cf-uninstall.log'
$code = Invoke-Silently $uninstaller[0].FullName @('/VERYSILENT', '/NORESTART', "/LOG=`"$uninstallLog`"")
Check ($code -eq 0) 'uninstall: exit code 0' "exit code $code"

# The uninstaller finishes in a second process; give it time to remove the folder.
$deadline = (Get-Date).AddSeconds(120)
while ((Test-Path -LiteralPath $AppDir) -and ((Get-Date) -lt $deadline)) { Start-Sleep -Milliseconds 500 }
Check (-not (Test-Path -LiteralPath $AppDir)) 'uninstall: app folder removed' $AppDir
Check (-not (Test-Path -LiteralPath $StartMenuGroup)) 'uninstall: Start menu group removed' $StartMenuGroup
Check (Test-Path -LiteralPath (Join-Path $ConfigDir 'basic') -PathType Container) 'uninstall: settings kept (silent uninstall answers No)'
Check (((Get-TreeHashes $ConfigDir) -join "`n") -ceq $configBeforeUninstall) 'uninstall, Remove my settings off: the settings folder is byte-identical'
Check ((Get-Content -LiteralPath $uninstallLog -Raw).Contains('CertiFried: remove my settings: no')) 'uninstall, Remove my settings off: the log says so'
$uninstallText = Get-Content -LiteralPath $uninstallLog -Raw
Check ($uninstallText.Contains("CertiFried: asked the wake listener to quit (pid $($wakeU.Id))")) 'uninstall: the wake listener was asked to quit'
Check ($wakeU.WaitForExit(5000)) 'uninstall: the wake listener has exited'
Check (@(Get-Process -Name 'certifried-wake' -ErrorAction SilentlyContinue).Count -eq 0) 'uninstall: no certifried-wake.exe runs'
Check ($null -eq (Get-WakeRunValue)) 'uninstall: the "CertiFried Studio wake" Run value is gone' "$(Get-WakeRunValue)"
Check ($uninstallText.Contains('CertiFried: removed the Run value "CertiFried Studio wake"')) 'uninstall: the log says the Run value was removed'

# ---------------------------------------------------------------- 6b. install for all users (Task 3.4)

# /ALLUSERS on an elevated runner: Program Files, Inno's uninstall entry in HKLM, the Start menu group for all users,
# the settings still in the user's own %APPDATA%\certifried-studio-app; Setup's wait (Task 2.15) matches the
# per-machine {app}; a clean uninstall. CI's runner is elevated, so there it must run; elsewhere it runs only elevated.
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if ($env:GITHUB_ACTIONS -eq 'true') {
    Check $isAdmin 'all users: the CI runner is elevated (the /ALLUSERS case is not skipped)'
}
if (-not $isAdmin) {
    Write-Host 'skip: all-users install (needs an elevated, disposable machine)'
} else {
    $PmDir = Join-Path $env:ProgramFiles 'CertiFried Studio App'
    $PmExe = Join-Path $PmDir 'bin\64bit\certifried-studio.exe'
    $UninstallKeyName = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{8F3C2A51-6B7D-4E2F-9A10-3C5D7E9B1F42}_is1'
    $PmKey = 'HKLM:\' + $UninstallKeyName
    $UserKey = 'HKCU:\' + $UninstallKeyName
    $PmGroup = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\CertiFried Studio App'
    Check (-not (Test-Path -LiteralPath $PmDir)) 'precondition: no all-users install yet' $PmDir
    Check (-not (Test-Path -LiteralPath $PmKey)) 'precondition: no all-users uninstall entry yet'
    Check (-not (Test-Path -LiteralPath $UserKey)) 'precondition: the per-user uninstall entry is gone (step 6)'
    # The kept installer from the per-user steps goes, so its return below is this install's doing.
    Remove-Item -LiteralPath $InstalledExe -Force

    $logPm = Join-Path $LogDir 'cf-install-allusers.log'
    $code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/ALLUSERS', "/LOG=`"$logPm`"")
    Check ($code -eq 0) 'all users (/ALLUSERS): exit code 0' "exit code $code"
    Check (Test-Path -LiteralPath $PmExe -PathType Leaf) 'all users: installed under Program Files' $PmExe
    Check ((Get-Item -LiteralPath $PmDir).FullName.StartsWith($env:ProgramFiles.TrimEnd('\') + '\', [System.StringComparison]::OrdinalIgnoreCase)) 'all users: the folder is inside Program Files'
    Check (Test-Path -LiteralPath $PmKey) 'all users: the uninstall entry is in HKLM'
    $location = (Get-ItemProperty -LiteralPath $PmKey).InstallLocation
    Check ($location.TrimEnd('\') -ieq $PmDir) 'all users: the HKLM entry names the Program Files folder (the updater reads it)' $location
    Check (-not (Test-Path -LiteralPath $UserKey)) 'all users: no per-user uninstall entry'
    Check (-not (Test-Path -LiteralPath $AppDir)) 'all users: nothing installed into the per-user folder' $AppDir
    Check (Test-Path -LiteralPath $PmGroup) 'all users: the Start menu group is the all-users one' $PmGroup
    Check (-not (Test-Path -LiteralPath (Join-Path $env:ProgramData 'certifried-studio-app'))) 'all users: no settings folder for all users (the settings stay per-user)'
    Check (Test-Path -LiteralPath $InstalledExe -PathType Leaf) 'all users: the kept installer is in the per-user settings folder' $InstalledExe
    $logPmText = Get-Content -LiteralPath $logPm -Raw
    Check ($logPmText.Contains("Backing up $ConfigDir")) 'all users: the per-user settings folder is backed up first'
    Check ($logPmText.Contains("CertiFried: setup finished: installed $Version")) 'all users: Setup finished'

    # Task 2.15's wait with the per-machine {app}: a process running from Program Files\CertiFried Studio App.
    $pmDummy = Join-Path $PmDir 'bin\64bit\cf-wait-dummy.exe'
    Copy-Item -LiteralPath $Ping -Destination $pmDummy -Force
    $pmInside = Start-WaitDummy $pmDummy 8
    Start-Sleep -Milliseconds 500
    $logPm2 = Join-Path $LogDir 'cf-install-allusers-2.log'
    $code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/ALLUSERS', "/LOG=`"$logPm2`"")
    Check ($code -eq 0) 'all users, app still closing: exit code 0' "exit code $code"
    $logPm2Text = Get-Content -LiteralPath $logPm2 -Raw
    Check ($logPm2Text.Contains("CertiFried: waiting up to 60 s for 1 process(es) running from $PmDir")) 'all users: Setup waits for the process in the Program Files folder'
    Check ($logPm2Text.Contains("CertiFried: still running from the app folder: cf-wait-dummy.exe (pid $($pmInside.Id))")) 'all users: Setup logs the running process (name and pid)'
    Check ($logPm2Text.Contains("CertiFried: setup finished: installed $Version")) 'all users: Setup finished after the wait'
    $null = $pmInside.WaitForExit(60000)
    Remove-Item -LiteralPath $pmDummy -Force

    # A clean uninstall: the folder, the HKLM entry and the all-users Start menu group go; the settings stay.
    $pmUninstaller = @(Get-ChildItem -LiteralPath $PmDir -File -Filter 'unins*.exe' | Sort-Object Name)
    Check ($pmUninstaller.Count -ge 1) 'all users, uninstall: uninstaller exists' $PmDir
    $code = Invoke-Silently $pmUninstaller[0].FullName @('/VERYSILENT', '/NORESTART', "/LOG=`"$(Join-Path $LogDir 'cf-uninstall-allusers.log')`"")
    Check ($code -eq 0) 'all users, uninstall: exit code 0' "exit code $code"
    $deadline = (Get-Date).AddSeconds(120)
    while ((Test-Path -LiteralPath $PmDir) -and ((Get-Date) -lt $deadline)) { Start-Sleep -Milliseconds 500 }
    Check (-not (Test-Path -LiteralPath $PmDir)) 'all users, uninstall: the Program Files folder is removed' $PmDir
    Check (-not (Test-Path -LiteralPath $PmKey)) 'all users, uninstall: the HKLM entry is removed'
    Check (-not (Test-Path -LiteralPath $PmGroup)) 'all users, uninstall: the all-users Start menu group is removed' $PmGroup
    Check (Test-Path -LiteralPath (Join-Path $ConfigDir 'basic') -PathType Container) 'all users, uninstall: the per-user settings are kept'
}

# ---------------------------------------------------------------- 6c. uninstall with "Remove my settings" on (Task 4.3)

# A per-user install again, then a silent uninstall with /REMOVESETTINGS=1 (what ticking "Remove my settings" does):
# exactly %APPDATA%\certifried-studio-app goes. %APPDATA%\obs-studio, %APPDATA%\CertiFried Studio and a folder whose name
# only starts the same stay byte-identical.
$NearbyDir = Join-Path $env:APPDATA 'certifried-studio-app-nearby'
Write-Utf8 (Join-Path $NearbyDir 'sentinel.txt') 'must survive'
$nearbyBefore = (Get-TreeHashes $NearbyDir) -join "`n"
$obsBeforeRemove = (Get-TreeHashes $ObsDir) -join "`n"
$electronConfigBeforeRemove = (Get-TreeHashes $ElectronConfigDir) -join "`n"
# The byte-identical checks below compare real fixtures, never '' with ''.
Check ($obsBeforeRemove.Contains('basic\scenes\Fixture.json=')) 'remove my settings: the %APPDATA%\obs-studio fixture is there to compare'
Check ($electronConfigBeforeRemove.Contains('installer-test-sentinel.txt=')) 'remove my settings: the %APPDATA%\CertiFried Studio fixture is there to compare'
Check ($nearbyBefore.Contains('sentinel.txt=')) 'remove my settings: the certifried-studio-app-nearby fixture is there to compare'
$logRs = Join-Path $LogDir 'cf-install-remove-settings.log'
$code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$logRs`"")
Check ($code -eq 0) 'remove my settings: the per-user install exit code 0' "exit code $code"
Check (Test-Path -LiteralPath $AppExe -PathType Leaf) 'remove my settings: installed again' $AppExe
Stop-App
Check (Test-Path -LiteralPath (Join-Path $ConfigDir 'basic') -PathType Container) 'remove my settings: the settings folder is there before the uninstall'
$uninstaller = @(Get-ChildItem -LiteralPath $AppDir -File -Filter 'unins*.exe' | Sort-Object Name)
Check ($uninstaller.Count -ge 1) 'remove my settings: uninstaller exists' $AppDir
$uninstallRsLog = Join-Path $LogDir 'cf-uninstall-remove-settings.log'
$code = Invoke-Silently $uninstaller[0].FullName @('/VERYSILENT', '/NORESTART', '/REMOVESETTINGS=1', "/LOG=`"$uninstallRsLog`"")
Check ($code -eq 0) 'remove my settings: uninstall exit code 0' "exit code $code"
$deadline = (Get-Date).AddSeconds(120)
while (((Test-Path -LiteralPath $AppDir) -or (Test-Path -LiteralPath $ConfigDir)) -and ((Get-Date) -lt $deadline)) { Start-Sleep -Milliseconds 500 }
Check (-not (Test-Path -LiteralPath $AppDir)) 'remove my settings: app folder removed' $AppDir
Check (-not [System.IO.Directory]::Exists('\\?\' + $ConfigDir)) 'remove my settings: %APPDATA%\certifried-studio-app is gone (backups with long paths included)' $ConfigDir
$uninstallRsText = Get-Content -LiteralPath $uninstallRsLog -Raw
Check ($uninstallRsText.Contains('CertiFried: remove my settings: yes')) 'remove my settings: the log says it was asked for'
Check ($uninstallRsText.Contains("CertiFried: settings folder removed: $ConfigDir")) 'remove my settings: the log names exactly that folder'
Check (((Get-TreeHashes $ObsDir) -join "`n") -ceq $obsBeforeRemove) 'remove my settings: %APPDATA%\obs-studio is byte-identical'
Check (((Get-TreeHashes $ElectronConfigDir) -join "`n") -ceq $electronConfigBeforeRemove) 'remove my settings: %APPDATA%\CertiFried Studio is byte-identical'
Check (((Get-TreeHashes $NearbyDir) -join "`n") -ceq $nearbyBefore) 'remove my settings: %APPDATA%\certifried-studio-app-nearby is byte-identical'
Remove-Item -LiteralPath $NearbyDir -Recurse -Force

# ---------------------------------------------------------------- 7. untouched folders (Review Focus 4)

Check (((Get-TreeHashes $ObsDir) -join "`n") -ceq $obsBefore) '%APPDATA%\obs-studio is byte-identical before and after'
Check (((Get-TreeHashes $ElectronConfigDir) -join "`n") -ceq $electronConfigBefore) '%APPDATA%\CertiFried Studio untouched'
Check (((Get-TreeHashes $ElectronAppDir) -join "`n") -ceq $electronAppBefore) '%LOCALAPPDATA%\Programs\CertiFried Studio untouched'

Write-Host 'PASS'
exit 0
