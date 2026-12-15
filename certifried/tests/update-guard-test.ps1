<#
.SYNOPSIS
  Focused test of the installer's update guard (certifried/installer/update-guard.iss, 2026-12-14).

.DESCRIPTION
  Builds certifried/tests/update-guard-test.iss (a Setup with the same update-guard calls as certifried-studio.iss and a
  tiny package) and runs it silently, the way the updater runs the real Setup, against a scratch "app folder" under a new
  temporary folder. It writes only inside that temporary folder, so it is safe on any PC. It never ends a process.

    1. A finished update: studio-engine and veyra-headless hold only the new files (an old file is gone), nothing is
       left at <name>.cf-previous, the "update installing" mutex exists while Setup runs and is gone after it.
    2. An update that stops part-way (bin\held.dll, installed last, is held open, so Setup stops after both folders were
       installed): Setup fails, and both folders are exactly as before the update; nothing left at .cf-previous.
    3. A folder that cannot be set aside (a file in veyra-headless is held open): Setup stops before copying anything;
       studio-engine, renamed first, is put back; both folders exactly as before.
    4. What a killed Setup leaves: veyra-headless missing with veyra-headless.cf-previous present, and a stale
       studio-engine.cf-previous next to studio-engine. The next Setup finishes and leaves no .cf-previous.

  Prints "PASS" and exits 0 when every assert holds; exits 1 on the first failed assert, 2 when ISCC is missing.

.EXAMPLE
  pwsh -NoProfile -File certifried\tests\update-guard-test.ps1 -Iscc 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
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

# The same name as UpdateGuardMutexName (update-guard.iss) and build rule U01.
$MutexName = 'Local\CertiFriedStudioApp-UpdateInstalling'

$Root = Join-Path ([System.IO.Path]::GetTempPath()) ('cf-update-guard-test-' + [System.Guid]::NewGuid().ToString('N').Substring(0, 12))
$Pkg = Join-Path $Root 'package'
$AppDir = Join-Path $Root 'CertiFried Studio App'
Write-Host "Test folder: $Root"

function Write-Files([string] $Dir, [hashtable] $Files) {
    foreach ($name in $Files.Keys) {
        $path = Join-Path $Dir $name
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
        Set-Content -LiteralPath $path -Value $Files[$name] -NoNewline
    }
}

# The new version's package.
Write-Files $Pkg @{
    'studio-engine\engine.js'              = 'new engine'
    'studio-engine\node_modules\m\index.js' = 'new module'
    'veyra-headless\veyra-headless.exe'    = 'new veyra'
    'veyra-headless\shaders\a.hlsl'        = 'new shader'
    'bin\held.dll'                         = 'new held'
}

# The installed old version: every folder's files with their contents, and files the new version no longer has.
$Old = @{
    'studio-engine\engine.js'              = 'old engine'
    'studio-engine\node_modules\m\index.js' = 'old module'
    'studio-engine\node_modules\gone\x.js' = 'old only'
    'veyra-headless\veyra-headless.exe'    = 'old veyra'
    'veyra-headless\old-only.dll'          = 'old only'
    'veyra-headless\shaders\a.hlsl'        = 'old shader'
    'bin\held.dll'                         = 'old held'
}

function Reset-App {
    if (Test-Path -LiteralPath $AppDir) { Remove-Item -LiteralPath $AppDir -Recurse -Force }
    Write-Files $AppDir $Old
}

# relative path -> content, for every file under $Dir.
function Snapshot([string] $Dir) {
    $map = @{}
    if (-not (Test-Path -LiteralPath $Dir)) { return $map }
    foreach ($f in Get-ChildItem -LiteralPath $Dir -Recurse -File) {
        $map[$f.FullName.Substring($Dir.Length + 1)] = Get-Content -LiteralPath $f.FullName -Raw
    }
    return $map
}

function Same([hashtable] $A, [hashtable] $B) {
    if ($A.Count -ne $B.Count) { return $false }
    foreach ($k in $A.Keys) { if (-not $B.ContainsKey($k) -or $B[$k] -ne $A[$k]) { return $false } }
    return $true
}

function Describe([hashtable] $M) { ($M.Keys | Sort-Object | ForEach-Object { "$_=$($M[$_])" }) -join '; ' }

function Leftovers { @(Get-ChildItem -LiteralPath $AppDir -Directory | Where-Object { $_.Name -like '*.cf-previous' }) }

function Mutex-Exists {
    $m = $null
    $found = [System.Threading.Mutex]::TryOpenExisting($MutexName, [ref] $m)
    if ($m) { $m.Dispose() }
    return $found
}

# Runs the test Setup silently; returns @{ Code; Log; MutexSeen }.
function Run-Setup([string] $Label, [int] $PauseMs = 0) {
    $log = Join-Path $Root "$Label.log"
    $argList = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/TESTDIR=`"$AppDir`"", "/LOG=`"$log`"", "/PAUSEMS=$PauseMs")
    $p = Start-Process -FilePath $Setup -ArgumentList $argList -PassThru
    $seen = $false
    while (-not $p.HasExited) {
        if (Mutex-Exists) { $seen = $true }
        Start-Sleep -Milliseconds 100
    }
    $p.WaitForExit()
    return @{ Code = $p.ExitCode; Log = (Get-Content -LiteralPath $log -Raw); MutexSeen = $seen }
}

# ---------------------------------------------------------------- build

$OutDir = Join-Path $Root 'setup'
& $Iscc /Q "/DPkg=$Pkg" "/O$OutDir" (Join-Path $PSScriptRoot 'update-guard-test.iss')
Check ($LASTEXITCODE -eq 0) 'build: update-guard-test.iss compiles' "iscc exit code $LASTEXITCODE"
$Setup = Join-Path $OutDir 'update-guard-test.exe'
Check (Test-Path -LiteralPath $Setup -PathType Leaf) 'build: update-guard-test.exe exists' $Setup
Check (-not (Mutex-Exists)) 'no update mutex before any Setup runs'

$NewEngine = @{ 'engine.js' = 'new engine'; 'node_modules\m\index.js' = 'new module' }
$NewVeyra = @{ 'veyra-headless.exe' = 'new veyra'; 'shaders\a.hlsl' = 'new shader' }
function OldOf([string] $Folder) {
    $m = @{}
    foreach ($k in $Old.Keys) { if ($k.StartsWith("$Folder\")) { $m[$k.Substring($Folder.Length + 1)] = $Old[$k] } }
    return $m
}

# ---------------------------------------------------------------- 1. a finished update

Reset-App
$r = Run-Setup 'finished' 2000
Check ($r.Code -eq 0) '1: Setup finishes' "exit code $($r.Code)"
Check $r.MutexSeen '1: the update mutex exists while Setup runs'
Check (-not (Mutex-Exists)) '1: the update mutex is gone after Setup'
$e = Snapshot (Join-Path $AppDir 'studio-engine'); $v = Snapshot (Join-Path $AppDir 'veyra-headless')
Check (Same $e $NewEngine) '1: studio-engine holds only the new files' (Describe $e)
Check (Same $v $NewVeyra) '1: veyra-headless holds only the new files' (Describe $v)
Check (@(Leftovers).Count -eq 0) '1: nothing left at .cf-previous' ((Leftovers) -join ', ')
Check ($r.Log -match 'set aside .*veyra-headless as .*veyra-headless\.cf-previous') '1: the log says veyra-headless was set aside'
Check ($r.Log -match 'deleted .*veyra-headless\.cf-previous \(the install has finished\)') '1: the log says the set-aside copy was deleted'

# ---------------------------------------------------------------- 2. an update that stops part-way

Reset-App
$held = [System.IO.File]::Open((Join-Path $AppDir 'bin\held.dll'), 'Open', 'Read', 'None')
try {
    $r = Run-Setup 'stopped'
} finally {
    $held.Dispose()
}
Check ($r.Code -ne 0) '2: Setup fails when bin\held.dll is in use' "exit code $($r.Code)"
Check ($r.Log -match 'Rolling back changes') '2: Inno rolled back (the folders had been installed)'
$e = Snapshot (Join-Path $AppDir 'studio-engine'); $v = Snapshot (Join-Path $AppDir 'veyra-headless')
Check (Same $e (OldOf 'studio-engine')) '2: studio-engine is exactly as before the update' (Describe $e)
Check (Same $v (OldOf 'veyra-headless')) '2: veyra-headless is exactly as before the update (Veyra not lost)' (Describe $v)
Check (@(Leftovers).Count -eq 0) '2: nothing left at .cf-previous' ((Leftovers) -join ', ')
Check ($r.Log -match 'putting the replaced folders back') '2: the log says the folders are put back'
Check (-not (Mutex-Exists)) '2: the update mutex is gone after Setup'

# ---------------------------------------------------------------- 3. a folder that cannot be set aside

Reset-App
$held = [System.IO.File]::Open((Join-Path $AppDir 'veyra-headless\old-only.dll'), 'Open', 'Read', 'None')
try {
    $r = Run-Setup 'blocked'
} finally {
    $held.Dispose()
}
Check ($r.Code -ne 0) '3: Setup stops when veyra-headless cannot be set aside' "exit code $($r.Code)"
Check ($r.Log -match 'could not be set aside; nothing was changed') '3: the log says nothing was changed'
$e = Snapshot (Join-Path $AppDir 'studio-engine'); $v = Snapshot (Join-Path $AppDir 'veyra-headless')
Check (Same $e (OldOf 'studio-engine')) '3: studio-engine (set aside first) is put back as it was' (Describe $e)
Check (Same $v (OldOf 'veyra-headless')) '3: veyra-headless is as it was' (Describe $v)
Check ((Get-Content -LiteralPath (Join-Path $AppDir 'bin\held.dll') -Raw) -eq 'old held') '3: no file was installed'
Check (@(Leftovers).Count -eq 0) '3: nothing left at .cf-previous' ((Leftovers) -join ', ')

# ---------------------------------------------------------------- 4. what a killed Setup leaves

Reset-App
Rename-Item -LiteralPath (Join-Path $AppDir 'veyra-headless') -NewName 'veyra-headless.cf-previous'
Write-Files (Join-Path $AppDir 'studio-engine.cf-previous') @{ 'stale.js' = 'stale' }
$r = Run-Setup 'leftovers'
Check ($r.Code -eq 0) '4: Setup finishes after a killed one' "exit code $($r.Code)"
Check ($r.Log -match 'veyra-headless\.cf-previous was left by a Setup that did not finish; putting it back first') '4: the left copy is put back first'
$e = Snapshot (Join-Path $AppDir 'studio-engine'); $v = Snapshot (Join-Path $AppDir 'veyra-headless')
Check (Same $e $NewEngine) '4: studio-engine holds only the new files' (Describe $e)
Check (Same $v $NewVeyra) '4: veyra-headless holds only the new files' (Describe $v)
Check (@(Leftovers).Count -eq 0) '4: nothing left at .cf-previous' ((Leftovers) -join ', ')

Remove-Item -LiteralPath $Root -Recurse -Force -ErrorAction SilentlyContinue
Write-Host 'PASS'
exit 0
