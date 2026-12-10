<#
.SYNOPSIS
  End-to-end test of the CertiFried Studio per-user installer (Task 8).

.DESCRIPTION
  RUN THIS ONLY ON A DISPOSABLE RUNNER OR VM, NEVER ON THE OWNER'S PC.
  It writes a fixture into %APPDATA%\obs-studio, installs into the user profile,
  re-installs, and uninstalls. Without -Disposable it refuses to run unless GITHUB_ACTIONS
  is "true" and %APPDATA%\obs-studio does not exist yet.

  Steps and asserts:
    - creates %APPDATA%\obs-studio\basic\scenes\Fixture.json and global.ini, and hashes
      every file under %APPDATA%\obs-studio (plus sentinels in the Electron Studio folders);
    - installs with /VERYSILENT /SUPPRESSMSGBOXES /TASKS=copyobs;
    - asserts the app and the copied settings exist, no .pdb or package bookkeeping was
      installed, updates\installed\<v>.exe exists, and installed.json records its SHA-256 (R23);
    - edits the copied scene collection to {"name":"UserEdited"}, re-runs the installer the way
      the updater does (no /TASKS), and asserts exactly 1 folder under backups\, that the backup
      holds the UserEdited state, and that the update did not re-copy OBS settings over it;
    - uninstalls with /VERYSILENT and asserts the app folder is gone and the settings stay;
    - asserts %APPDATA%\obs-studio and the Electron Studio folders are byte-identical
      before and after (Review Focus 4).

  Prints "PASS" and exits 0 when every assert holds. Exits 1 on the first failed assert,
  printing which one. Exits 2 on a usage error or when refusing to run.

.EXAMPLE
  powershell -NoProfile -File certifried\tests\installer-test.ps1 -Installer out\installer\CertiFried-Studio-33.0.3-cf.14-Setup.exe -Disposable
#>
param(
    [Parameter(Mandatory = $true)] [string] $Installer,
    [string] $Version = '',
    [switch] $Disposable,
    [int] $TimeoutSeconds = 600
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

# Relative path = SHA-256 for every file under $Root, sorted, so two snapshots compare as text.
function Get-TreeHashes([string] $Root) {
    if (-not (Test-Path -LiteralPath $Root -PathType Container)) { return @() }
    $full = (Resolve-Path -LiteralPath $Root).Path.TrimEnd('\')
    $lines = @(Get-ChildItem -LiteralPath $full -Recurse -File -Force | Sort-Object FullName | ForEach-Object {
            '{0}={1}' -f $_.FullName.Substring($full.Length + 1), (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash
        })
    return $lines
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
$StartMenuGroup = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\CertiFried Studio (new)'
$InstalledDir = Join-Path $ConfigDir 'updates\installed'
$InstalledExe = Join-Path $InstalledDir "$Version.exe"
$InstalledJson = Join-Path $InstalledDir 'installed.json'
$BackupsDir = Join-Path $ConfigDir 'backups'
$LogDir = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { $env:TEMP }

Write-Host "Installer: $Installer"
Write-Host "Version:   $Version"

# The asserts below (exactly 1 backup, settings copied) need a clean profile.
Check (-not (Test-Path -LiteralPath $ConfigDir)) 'precondition: no CertiFried Studio settings folder yet' $ConfigDir
Check (-not (Test-Path -LiteralPath $AppDir)) 'precondition: CertiFried Studio App not installed yet' $AppDir

# ---------------------------------------------------------------- fixture and snapshot

New-Item -ItemType Directory -Force -Path (Join-Path $ObsDir 'basic\scenes') | Out-Null
$fixtureJson = '{"name":"Fixture"}'
[System.IO.File]::WriteAllText((Join-Path $ObsDir 'basic\scenes\Fixture.json'), $fixtureJson)
[System.IO.File]::WriteAllText((Join-Path $ObsDir 'global.ini'), "[General]`r`nFirstRun=true`r`n")

# Sentinels in the Electron Studio folders, which the installer must never touch.
foreach ($d in @($ElectronConfigDir, $ElectronAppDir)) {
    New-Item -ItemType Directory -Force -Path $d | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $d 'installer-test-sentinel.txt'), 'must survive')
}

$obsBefore = (Get-TreeHashes $ObsDir) -join "`n"
$electronConfigBefore = (Get-TreeHashes $ElectronConfigDir) -join "`n"
$electronAppBefore = (Get-TreeHashes $ElectronAppDir) -join "`n"
Check ($obsBefore -ne '') 'fixture: obs-studio snapshot is not empty'

# ---------------------------------------------------------------- 1. fresh install with copyobs

$code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/TASKS="copyobs"', "/LOG=`"$(Join-Path $LogDir 'cf-install-1.log')`"")
Check ($code -eq 0) 'install 1: exit code 0' "exit code $code"

Check (Test-Path -LiteralPath $AppExe -PathType Leaf) 'install 1: bin\64bit\certifried-studio.exe installed' $AppExe
$pdbs = @(Get-ChildItem -LiteralPath $AppDir -Recurse -File -Force -Filter '*.pdb')
Check ($pdbs.Count -eq 0) 'install 1: no .pdb files installed' "$($pdbs.Count) found"
foreach ($n in @('certifried-manifest.json', '.certifried-package-out', 'portable_mode.txt')) {
    Check (-not (Test-Path -LiteralPath (Join-Path $AppDir $n))) "install 1: $n not installed"
}
Check (Test-Path -LiteralPath $StartMenuGroup -PathType Container) 'install 1: Start menu group created' $StartMenuGroup

$copiedFixture = Join-Path $ConfigDir 'basic\scenes\Fixture.json'
Check (Test-Path -LiteralPath $copiedFixture -PathType Leaf) 'install 1: OBS scene collection copied' $copiedFixture
Check ([System.IO.File]::ReadAllText($copiedFixture) -eq $fixtureJson) 'install 1: copied scene collection is unchanged'
Check (Test-Path -LiteralPath (Join-Path $ConfigDir 'global.ini') -PathType Leaf) 'install 1: global.ini copied'
Check (-not (Test-Path -LiteralPath $BackupsDir)) 'install 1: no backup on a fresh install'

Check (Test-Path -LiteralPath $InstalledExe -PathType Leaf) "install 1: updates\installed\$Version.exe kept" $InstalledExe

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

# ---------------------------------------------------------------- 2. re-install, as the updater runs it

# Edit the copied scene collection so a silent update re-copying OBS settings would show up.
$userEditedJson = '{"name":"UserEdited"}'
[System.IO.File]::WriteAllText($copiedFixture, $userEditedJson)

$code = Invoke-Silently $Installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$(Join-Path $LogDir 'cf-install-2.log')`"")
Check ($code -eq 0) 'install 2: exit code 0' "exit code $code"

$backups = @(Get-ChildItem -LiteralPath $BackupsDir -Directory -Force -ErrorAction SilentlyContinue)
Check ($backups.Count -eq 1) 'install 2: exactly 1 folder under backups\' "$($backups.Count) found"
$backup = $backups[0].FullName
$pattern = '^\d{4}-\d{2}-\d{2}_\d{6}-before-' + [regex]::Escape($Version) + '(-\d+)?$'
Check ($backups[0].Name -match $pattern) 'install 2: backup folder is named <yyyy-mm-dd_hhnnss>-before-<v>' $backups[0].Name
$backupFixture = Join-Path $backup 'basic\scenes\Fixture.json'
Check (Test-Path -LiteralPath $backupFixture -PathType Leaf) 'install 2: backup holds the scene collection'
Check ([System.IO.File]::ReadAllText($backupFixture) -eq $userEditedJson) 'install 2: backup holds the pre-update (UserEdited) scene collection' ([System.IO.File]::ReadAllText($backupFixture))
foreach ($n in @('backups', 'updates')) {
    Check (-not (Test-Path -LiteralPath (Join-Path $backup $n))) "install 2: backup excludes $n\"
}
Check (Test-Path -LiteralPath $copiedFixture -PathType Leaf) 'install 2: settings kept'
Check ([System.IO.File]::ReadAllText($copiedFixture) -eq $userEditedJson) 'install 2: silent update did not re-copy OBS settings (UserEdited kept)' ([System.IO.File]::ReadAllText($copiedFixture))
$keptExes = @(Get-ChildItem -LiteralPath $InstalledDir -File -Filter '*.exe')
Check ($keptExes.Count -eq 1) 'install 2: one kept installer for one version' "$($keptExes.Count) found"
Assert-InstalledRecord 'install 2'

# ---------------------------------------------------------------- 3. uninstall

$uninstaller = @(Get-ChildItem -LiteralPath $AppDir -File -Filter 'unins*.exe' | Sort-Object Name)
Check ($uninstaller.Count -ge 1) 'uninstall: uninstaller exists' $AppDir
$code = Invoke-Silently $uninstaller[0].FullName @('/VERYSILENT', '/NORESTART', "/LOG=`"$(Join-Path $LogDir 'cf-uninstall.log')`"")
Check ($code -eq 0) 'uninstall: exit code 0' "exit code $code"

# The uninstaller finishes in a second process; give it time to remove the folder.
$deadline = (Get-Date).AddSeconds(120)
while ((Test-Path -LiteralPath $AppDir) -and ((Get-Date) -lt $deadline)) { Start-Sleep -Milliseconds 500 }
Check (-not (Test-Path -LiteralPath $AppDir)) 'uninstall: app folder removed' $AppDir
Check (-not (Test-Path -LiteralPath $StartMenuGroup)) 'uninstall: Start menu group removed' $StartMenuGroup
Check (Test-Path -LiteralPath (Join-Path $ConfigDir 'basic') -PathType Container) 'uninstall: settings kept (silent uninstall answers No)'

# ---------------------------------------------------------------- 4. untouched folders (Review Focus 4)

Check (((Get-TreeHashes $ObsDir) -join "`n") -ceq $obsBefore) '%APPDATA%\obs-studio is byte-identical before and after'
Check (((Get-TreeHashes $ElectronConfigDir) -join "`n") -ceq $electronConfigBefore) '%APPDATA%\CertiFried Studio untouched'
Check (((Get-TreeHashes $ElectronAppDir) -join "`n") -ceq $electronAppBefore) '%LOCALAPPDATA%\Programs\CertiFried Studio untouched'

Write-Host 'PASS'
exit 0
