<#
.SYNOPSIS
  Focused test of the uninstaller's "Remove my settings" (certifried/installer/remove-settings.iss, Task 4.3).

.DESCRIPTION
  Builds certifried/tests/remove-settings-test.iss (a Setup and uninstaller with the same removal code and nothing else)
  and runs it silently against a made-up %APPDATA% under a new temporary folder. It writes no registry, nothing in the
  real %APPDATA% and nothing outside its temporary folder, so it is safe on any PC.

  The made-up %APPDATA% holds certifried-studio-app (with a file whose path is over 260 characters, a read-only file
  and a junction to a folder outside it), and next to it obs-studio, CertiFried Studio (Electron Studio's),
  certifried-studio-app-other and certifried-studio-app.bak, plus the junction's target. Every one is hashed first.

    1. The guard: SettingsRemovalRefusal refuses an empty %APPDATA%, a drive or share root, relative, \\?\ and \\.\
       paths, '.', '..', empty components, ':', '*' and '/', and accepts local and network folders (one log line each).
    2. Uninstall without /REMOVESETTINGS=1 (Remove my settings off): certifried-studio-app is kept byte-identical.
    3. Uninstall with /REMOVESETTINGS=1 and an empty /TESTAPPDATA=: refused and logged; nothing is deleted.
    4. Uninstall with /REMOVESETTINGS=1 (on): certifried-studio-app is gone, long path included (second DelTree on the
       \\?\ form; no command shell); the four folders next to it and the junction's target outside it are byte-identical.
    5. The settings folder is itself a junction: only the link goes, the target is byte-identical, and the log and the
       note say only the link was removed (never "removed").
    6. A file in the folder is held open: the log and the note say the folder was not fully removed and where the rest is.

  Prints "PASS" and exits 0 when every assert holds; exits 1 on the first failed assert.

.EXAMPLE
  pwsh -NoProfile -File certifried\tests\remove-settings-test.ps1 -Iscc 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
#>
param(
    [string] $Iscc = ''
)

Set-StrictMode -Version 3
$ErrorActionPreference = 'Stop'

function Fail([string] $Name, [string] $Detail = '') {
    Write-Host "FAIL: $Name"
    if ($Detail) { Write-Host "      $Detail" }
    exit 1
}

function Check([bool] $Condition, [string] $Name, [string] $Detail = '') {
    if (-not $Condition) { Fail $Name $Detail }
    Write-Host "ok:   $Name"
}

if (-not $Iscc) {
    $cmd = Get-Command iscc -ErrorAction SilentlyContinue
    $Iscc = if ($cmd) { $cmd.Source } else { "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" }
}
if (-not (Test-Path -LiteralPath $Iscc -PathType Leaf)) {
    Write-Host "ISCC not found: $Iscc (pass -Iscc <path to ISCC.exe>)"
    exit 2
}

$Root = Join-Path ([System.IO.Path]::GetTempPath()) ('cf-remove-settings-test-' + [System.Guid]::NewGuid().ToString('N').Substring(0, 12))
$AppData = Join-Path $Root 'AppData'
$Settings = Join-Path $AppData 'certifried-studio-app'
$Outside = Join-Path $Root 'outside'
$AppDir = Join-Path $Root 'app'
$Siblings = @('obs-studio', 'CertiFried Studio', 'certifried-studio-app-other', 'certifried-studio-app.bak') |
    ForEach-Object { Join-Path $AppData $_ }
New-Item -ItemType Directory -Force -Path $Root | Out-Null
Write-Host "Test folder: $Root"

# Writes UTF-8 without a BOM, creating the folder. Long paths go through the \\?\ prefix.
function Write-Utf8([string] $Path, [string] $Text) {
    $long = if ($Path.Length -ge 240) { '\\?\' + $Path } else { $Path }
    [System.IO.Directory]::CreateDirectory([System.IO.Path]::GetDirectoryName($long)) | Out-Null
    [System.IO.File]::WriteAllText($long, $Text, [System.Text.UTF8Encoding]::new($false))
}

# Relative path = SHA-256 for every file under $Dir (junctions not followed), sorted, so two snapshots compare as text.
function Get-TreeHashes([string] $Dir) {
    $long = '\\?\' + $Dir.TrimEnd('\')
    if (-not [System.IO.Directory]::Exists($long)) { return '' }
    $lines = New-Object System.Collections.Generic.List[string]
    $walk = {
        param([string] $d)
        foreach ($f in [System.IO.Directory]::GetFiles($d)) {
            $sha = [System.Security.Cryptography.SHA256]::Create()
            $stream = [System.IO.File]::OpenRead($f)
            try { $hash = [System.BitConverter]::ToString($sha.ComputeHash($stream)) } finally { $stream.Dispose(); $sha.Dispose() }
            $lines.Add($f.Substring($long.Length + 1) + '=' + $hash)
        }
        foreach ($sub in [System.IO.Directory]::GetDirectories($d)) {
            if (([System.IO.File]::GetAttributes($sub) -band [System.IO.FileAttributes]::ReparsePoint) -ne 0) {
                $lines.Add($sub.Substring($long.Length + 1) + '\ -> (link)')
                continue
            }
            & $walk $sub
        }
    }
    & $walk $long
    return (($lines | Sort-Object) -join "`n")
}

# ---------------------------------------------------------------- fixture

Write-Utf8 (Join-Path $Settings 'user.ini') "[General]`r`nFirstRun=true`r`n"
Write-Utf8 (Join-Path $Settings 'basic\scenes\Main.json') '{"name":"Main"}'
$deep = Join-Path $Settings ('backups\2026-12-13_120000-before-33.0.3-cf.1\plugin_config\obs-browser\' + ('d' * 60) + '\' + ('e' * 60) + '\' + ('f' * 60))
$longFile = Join-Path $deep 'Local Storage.log'
Write-Utf8 $longFile 'long path'
Check ($longFile.Length -gt 260) 'fixture: a settings file path is over 260 characters' "$($longFile.Length) characters"
$readOnly = Join-Path $Settings 'studio\settings.json'
Write-Utf8 $readOnly '{}'
Set-ItemProperty -LiteralPath $readOnly -Name IsReadOnly -Value $true
Write-Utf8 (Join-Path $Outside 'keep-me.txt') 'outside the settings folder'
New-Item -ItemType Junction -Path (Join-Path $Settings 'linked') -Target $Outside | Out-Null
foreach ($s in $Siblings) { Write-Utf8 (Join-Path $s 'sentinel.txt') ('must survive: ' + (Split-Path -Leaf $s)) }
Write-Utf8 (Join-Path $AppData 'obs-studio\basic\scenes\Untitled.json') '{"name":"Untitled"}'

$before = @{}
foreach ($d in @($Settings, $Outside) + $Siblings) { $before[$d] = Get-TreeHashes $d }
Check ($before[$Settings].Contains('Local Storage.log=')) 'fixture: the settings snapshot holds the long-path file'
Check ($before[$Settings].Contains('linked\ -> (link)')) 'fixture: the settings snapshot lists the junction, not its target'

# ---------------------------------------------------------------- build

$OutDir = Join-Path $Root 'setup'
& $Iscc /Q "/O$OutDir" (Join-Path $PSScriptRoot 'remove-settings-test.iss')
Check ($LASTEXITCODE -eq 0) 'build: remove-settings-test.iss compiles' "iscc exit code $LASTEXITCODE"
$Setup = Join-Path $OutDir 'remove-settings-test.exe'
Check (Test-Path -LiteralPath $Setup -PathType Leaf) 'build: remove-settings-test.exe exists' $Setup

# Runs a program silently, waits up to 120 s, returns its exit code.
function Invoke-Silently([string] $Exe, [string[]] $Arguments) {
    $p = Start-Process -FilePath $Exe -ArgumentList $Arguments -PassThru
    $null = $p.Handle
    if (-not $p.WaitForExit(120000)) { Fail "$([System.IO.Path]::GetFileName($Exe)) finished within 120 s" }
    return $p.ExitCode
}

function Install-Test([string] $Name) {
    $code = Invoke-Silently $Setup @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/TESTDIR=`"$Root`"", "/DIR=`"$AppDir`"", "/LOG=`"$(Join-Path $Root "$Name-install.log")`"")
    Check ($code -eq 0) "${Name}: the test Setup installs (exit code 0)" "exit code $code"
    Check (Test-Path -LiteralPath (Join-Path $AppDir 'unins000.exe') -PathType Leaf) "${Name}: its uninstaller exists"
}

# The uninstaller hands over to a second copy of itself; its log is complete once the app folder is gone.
function Uninstall-Test([string] $Name, [string[]] $Extra) {
    $log = Join-Path $Root "$Name-uninstall.log"
    $code = Invoke-Silently (Join-Path $AppDir 'unins000.exe') (@('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$log`"") + $Extra)
    Check ($code -eq 0) "${Name}: the uninstaller exits with code 0" "exit code $code"
    $deadline = (Get-Date).AddSeconds(60)
    while ((Test-Path -LiteralPath $AppDir) -and ((Get-Date) -lt $deadline)) { Start-Sleep -Milliseconds 250 }
    Check (-not (Test-Path -LiteralPath $AppDir)) "${Name}: the uninstall finished (app folder gone)"
    $text = ''
    for ($i = 0; ($i -lt 40) -and -not $text.Contains('Log closed.'); $i++) {
        Start-Sleep -Milliseconds 250
        if (Test-Path -LiteralPath $log) { $text = Get-Content -LiteralPath $log -Raw }
    }
    return $text
}

# ---------------------------------------------------------------- 1. the guard

$code = Invoke-Silently $Setup @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/TESTDIR=`"$Root`"", '/GUARDCHECK=1', "/LOG=`"$(Join-Path $Root 'guard.log')`"")
Check ($code -ne 0) 'guard: the guard check stops Setup before installing' "exit code $code"
$guard = Get-Content -LiteralPath (Join-Path $Root 'guard.log') -Raw
Check ($guard.Contains('remove-settings-test: guard check done')) 'guard: the check ran'
Check (-not (Test-Path -LiteralPath $AppDir)) 'guard: nothing was installed'
function Get-Guard([string] $Value) {
    $m = [regex]::Match($guard, 'guard: \[' + [regex]::Escape($Value) + '\] -> \[([^\]\r\n]*)\] \[([^\]\r\n]*)\]')
    if (-not $m.Success) { Fail "guard: a line for [$Value]" }
    return [pscustomobject]@{ Why = $m.Groups[1].Value; Dir = $m.Groups[2].Value }
}
foreach ($bad in @('', '   ', 'C:', 'C:\', 'relative\AppData', '\AppData', '\\?\C:\Users\x\AppData\Roaming',
        '\\.\C:\Users\x\AppData\Roaming', '\\server', '\\server\share', '\\server\share\', 'C:\Users\..\Roaming',
        'C:\Users\.\Roaming', 'C:\Users\\Roaming', 'C:\Users\x:y\Roaming', 'C:\Users\*\Roaming',
        'C:/Users/x/AppData/Roaming')) {
    $g = Get-Guard $bad
    Check (($g.Why -ne '') -and ($g.Dir -eq '')) "guard: [$bad] is refused" $g.Why
}
foreach ($pair in @(
        @('C:\Users\x\AppData\Roaming', 'C:\Users\x\AppData\Roaming\certifried-studio-app'),
        @('C:\Users\x\AppData\Roaming\', 'C:\Users\x\AppData\Roaming\certifried-studio-app'),
        @('D:\Profiles\x', 'D:\Profiles\x\certifried-studio-app'),
        @('\\server\share\x\AppData\Roaming', '\\server\share\x\AppData\Roaming\certifried-studio-app'))) {
    $g = Get-Guard $pair[0]
    Check (($g.Why -eq '') -and ($g.Dir -ceq $pair[1])) "guard: [$($pair[0])] gives $($pair[1])" "$($g.Why) [$($g.Dir)]"
}
$emptyWhy = (Get-Guard '').Why
Check ($emptyWhy.Contains('not set')) 'guard: an empty %APPDATA% says it is not set' $emptyWhy
Check ((Get-Guard 'C:\').Why.Contains('drive or share root')) 'guard: a drive root says so'

# ---------------------------------------------------------------- 2. Remove my settings off

Install-Test 'off'
$log = Uninstall-Test 'off' @("/TESTAPPDATA=`"$AppData`"")
Check ($log.Contains('remove-settings-test: settings kept (no /REMOVESETTINGS=1)')) 'off: the uninstaller kept the settings'
Check (-not $log.Contains('CertiFried: removing the settings folder')) 'off: nothing was removed'
foreach ($d in @($Settings, $Outside) + $Siblings) {
    Check ((Get-TreeHashes $d) -ceq $before[$d]) "off: $(Split-Path -Leaf $d) is byte-identical"
}

# ---------------------------------------------------------------- 3. on, but %APPDATA% is empty: refused

Install-Test 'empty'
$log = Uninstall-Test 'empty' @('/REMOVESETTINGS=1', '/TESTAPPDATA=')
Check ($log.Contains("CertiFried: settings not removed: the user's application data folder (%APPDATA%) is not set")) 'empty: the removal is refused and logged'
Check ($log.Contains('remove-settings-test: removed=0 note=[Your CertiFried Studio settings were not removed: the user''s application data folder (%APPDATA%) is not set.]')) 'empty: nothing was removed, and the person is told why'
foreach ($d in @($Settings, $Outside) + $Siblings) {
    Check ((Get-TreeHashes $d) -ceq $before[$d]) "empty: $(Split-Path -Leaf $d) is byte-identical"
}

# ---------------------------------------------------------------- 4. Remove my settings on

Install-Test 'on'
$log = Uninstall-Test 'on' @('/REMOVESETTINGS=1', "/TESTAPPDATA=`"$AppData`"")
Check ($log.Contains("CertiFried: removing the settings folder $Settings")) 'on: the uninstaller removed the settings folder'
Check ($log.Contains('remove-settings-test: removed=1 note=[]')) 'on: the removal reports success, with nothing to tell the person'
Check ($log.Contains('through its \\?\ form (long paths)')) 'on: the long path went with the second DelTree on the \\?\ form (no command shell)'
Check (-not [System.IO.Directory]::Exists('\\?\' + $Settings)) 'on: certifried-studio-app is gone (long path included)' $Settings
foreach ($d in @($Outside) + $Siblings) {
    Check ((Get-TreeHashes $d) -ceq $before[$d]) "on: $(Split-Path -Leaf $d) is byte-identical"
}
Check (Test-Path -LiteralPath (Join-Path $Outside 'keep-me.txt') -PathType Leaf) "on: the junction's target outside the folder was not followed"

# ---------------------------------------------------------------- 5. the settings folder itself is a junction (fix round 1)

# Only the link goes; the folder it points to is never entered, and the log and the note say so (never "removed").
$AppDataLink = Join-Path $Root 'AppDataLink'
$LinkTarget = Join-Path $Root 'link-target'
Write-Utf8 (Join-Path $LinkTarget 'user.ini') "[General]`r`nFirstRun=true`r`n"
Write-Utf8 (Join-Path $LinkTarget 'basic\scenes\Main.json') '{"name":"Main"}'
New-Item -ItemType Directory -Force -Path $AppDataLink | Out-Null
$linkSettings = Join-Path $AppDataLink 'certifried-studio-app'
New-Item -ItemType Junction -Path $linkSettings -Target $LinkTarget | Out-Null
$targetBefore = Get-TreeHashes $LinkTarget
Check ($targetBefore -ne '') 'link: the junction target has files'
Install-Test 'link'
$log = Uninstall-Test 'link' @('/REMOVESETTINGS=1', "/TESTAPPDATA=`"$AppDataLink`"")
Check ($log.Contains("CertiFried: $linkSettings is a link to another folder; removing only the link, never what it points to")) 'link: the log says it is a link and only the link goes'
Check ($log.Contains("CertiFried: settings link removed: $linkSettings (the folder it pointed to was not changed)")) 'link: the log says only the link was removed'
Check (-not $log.Contains('CertiFried: settings folder removed')) 'link: the log never claims the settings were removed'
Check ($log.Contains('note=[' + $linkSettings + ' was a link to another folder. Only the link was removed; the files in the folder it pointed to were not changed.]')) 'link: the person is told only the link was removed'
Check (-not (Test-Path -LiteralPath $linkSettings)) 'link: the link is gone'
Check ((Get-TreeHashes $LinkTarget) -ceq $targetBefore) 'link: the folder it pointed to is byte-identical'

# ---------------------------------------------------------------- 6. a file in use: partly removed, and said so (fix round 1)

$AppDataBusy = Join-Path $Root 'AppDataBusy'
$busySettings = Join-Path $AppDataBusy 'certifried-studio-app'
Write-Utf8 (Join-Path $busySettings 'user.ini') "[General]`r`n"
Write-Utf8 (Join-Path $busySettings 'logs\in-use.txt') 'held open'
Install-Test 'busy'
$held = [System.IO.File]::Open((Join-Path $busySettings 'logs\in-use.txt'), 'Open', 'Read', 'None')
try {
    $log = Uninstall-Test 'busy' @('/REMOVESETTINGS=1', "/TESTAPPDATA=`"$AppDataBusy`"")
} finally {
    $held.Dispose()
}
Check ($log.Contains("CertiFried: could not fully remove $busySettings (a file in it may be in use or read-only)")) 'busy: the log says the folder was not fully removed'
Check ($log.Contains('remove-settings-test: removed=0 note=[Some of your CertiFried Studio settings could not be removed (a file may be in use). What is left is in ' + $busySettings + '; you can delete it yourself.]')) 'busy: the person is told what is left and where'
Check (Test-Path -LiteralPath (Join-Path $busySettings 'logs\in-use.txt') -PathType Leaf) 'busy: the file in use is still there'

# ---------------------------------------------------------------- clean up

if ($Root -and $Root.StartsWith([System.IO.Path]::GetTempPath(), [System.StringComparison]::OrdinalIgnoreCase) -and (Split-Path -Leaf $Root) -like 'cf-remove-settings-test-*') {
    Remove-Item -LiteralPath ('\\?\' + $Root) -Recurse -Force
}

Write-Host 'PASS'
exit 0
