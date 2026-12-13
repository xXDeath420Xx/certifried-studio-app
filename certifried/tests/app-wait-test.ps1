<#
.SYNOPSIS
  Focused test of the installer's wait for the app's processes (certifried/installer/app-wait.iss, Task 2.15).

.DESCRIPTION
  Builds certifried/tests/app-wait-test.iss (a Setup with the same PrepareToInstall wait and nothing to install) and runs
  it silently, the way the updater runs the real Setup, against a scratch "app folder" under a new temporary folder.
  Dummy processes are copies of Windows' ping.exe that end by themselves (ping -n <seconds> 127.0.0.1); the test never
  ends a process. It writes only inside its temporary folder, so it is safe on any PC.

    1. Only processes OUTSIDE the app folder run: a certifried-studio.exe in another folder and a cf-wait-dummy.exe in
       "<folder>2" (same name start). Setup does not wait and finishes.
    2. A dummy runs from the app folder for about 6 s: Setup waits for it, logs it (name and pid), then finishes;
       the outside dummies are never named and are still running when Setup is done.
    3. The same, with the dummy started by the folder's 8.3 short path (skipped when the volume has no short names).
    4. certifried-studio.exe runs from the app folder longer than the 60 s bound: Setup stops (non-zero exit code)
       after about 60 s, never reaches the install step, names it and says the app's own exe is still running; each
       running process is logged at most once per 5 s.

  Prints "PASS" and exits 0 when every assert holds; exits 1 on the first failed assert.

.EXAMPLE
  pwsh -NoProfile -File certifried\tests\app-wait-test.ps1 -Iscc 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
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

$Root = Join-Path ([System.IO.Path]::GetTempPath()) ('cf-app-wait-test-' + [System.Guid]::NewGuid().ToString('N').Substring(0, 12))
$AppDir = Join-Path $Root 'CertiFried Studio App'
$Bin = Join-Path $AppDir 'bin\64bit'
$SiblingBin = Join-Path $Root 'CertiFried Studio App2\bin\64bit'
$OtherBin = Join-Path $Root 'other\bin\64bit'
foreach ($d in @($Bin, $SiblingBin, $OtherBin)) { New-Item -ItemType Directory -Force -Path $d | Out-Null }
$Ping = Join-Path $env:SystemRoot 'System32\PING.EXE'
$InsideDummy = Join-Path $Bin 'cf-wait-dummy.exe'
$InsideApp = Join-Path $Bin 'certifried-studio.exe'
$SiblingDummy = Join-Path $SiblingBin 'cf-wait-dummy.exe'
$OtherApp = Join-Path $OtherBin 'certifried-studio.exe'
foreach ($f in @($InsideDummy, $InsideApp, $SiblingDummy, $OtherApp)) { Copy-Item -LiteralPath $Ping -Destination $f }
Write-Host "Test folder: $Root"

# ---------------------------------------------------------------- build

$OutDir = Join-Path $Root 'setup'
& $Iscc /Q "/O$OutDir" (Join-Path $PSScriptRoot 'app-wait-test.iss')
Check ($LASTEXITCODE -eq 0) 'build: app-wait-test.iss compiles' "iscc exit code $LASTEXITCODE"
$Setup = Join-Path $OutDir 'app-wait-test.exe'
Check (Test-Path -LiteralPath $Setup -PathType Leaf) 'build: app-wait-test.exe exists' $Setup

# ---------------------------------------------------------------- helpers

$script:Dummies = @()

# Starts a copy of ping.exe that runs about $Seconds seconds and ends by itself.
function Start-Dummy([string] $Exe, [int] $Seconds) {
    $p = Start-Process -FilePath $Exe -ArgumentList @('-n', [string]($Seconds + 1), '127.0.0.1') -WindowStyle Hidden -PassThru
    $null = $p.Handle
    $script:Dummies += $p
    return $p
}

# Runs the test Setup silently against the app folder; returns its exit code, run time and log text.
function Invoke-TestSetup([string] $Name) {
    $log = Join-Path $Root "$Name.log"
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process -FilePath $Setup -ArgumentList @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/TESTDIR=`"$AppDir`"", "/LOG=`"$log`"") -PassThru
    $null = $p.Handle
    # The wait is bounded at 60 s, so Setup ends by itself well within this.
    if (-not $p.WaitForExit(150000)) { Fail "${Name}: Setup finished within 150 s" 'the wait is not bounded' }
    $sw.Stop()
    return [pscustomobject]@{ Code = $p.ExitCode; Ms = $sw.ElapsedMilliseconds; Log = (Get-Content -LiteralPath $log -Raw) }
}

function Test-LogNamesPid([string] $Log, [int] $ProcessId) { return $Log.Contains("(pid $ProcessId)") }

# ---------------------------------------------------------------- 1. only processes outside the app folder

$other = Start-Dummy $OtherApp 50
$sibling = Start-Dummy $SiblingDummy 50
Start-Sleep -Milliseconds 500
$r = Invoke-TestSetup 'outside'
Check ($r.Code -eq 0) 'outside: Setup exit code 0' "exit code $($r.Code)"
Check ($r.Log.Contains('CertiFried: no process is running from')) 'outside: Setup sees no process running from the app folder'
Check (-not $r.Log.Contains('CertiFried: waiting up to')) 'outside: Setup did not wait'
Check ($r.Log.Contains('app-wait-test: install step reached')) 'outside: Setup reached the install step'
Check (-not (Test-LogNamesPid $r.Log $other.Id)) "outside: certifried-studio.exe in another folder (pid $($other.Id)) not named"
Check (-not (Test-LogNamesPid $r.Log $sibling.Id)) "outside: cf-wait-dummy.exe in '<app folder>2' (pid $($sibling.Id)) not named"
Check ((-not $other.HasExited) -and (-not $sibling.HasExited)) 'outside: the outside dummies are still running'

# ---------------------------------------------------------------- 2. a process inside the app folder exits in time

function Test-WaitsThenFinishes([string] $Name, [string] $Exe) {
    $inside = Start-Dummy $Exe 6
    Start-Sleep -Milliseconds 500
    $r = Invoke-TestSetup $Name
    Check ($r.Code -eq 0) "${Name}: Setup exit code 0" "exit code $($r.Code)"
    Check ($r.Log.Contains('CertiFried: waiting up to 60 s for 1 process(es) running from')) "${Name}: Setup logs the start of the wait"
    Check ($r.Log.Contains("CertiFried: still running from the app folder: cf-wait-dummy.exe (pid $($inside.Id))")) "${Name}: Setup logs the running dummy's name and pid"
    $m = [regex]::Match($r.Log, "CertiFried: the app's processes exited; waited (\d+)\.(\d) s")
    Check $m.Success "${Name}: Setup logs the outcome and the time waited"
    $waited = [int]$m.Groups[1].Value + [int]$m.Groups[2].Value / 10
    Check (($waited -ge 3) -and ($waited -lt 30)) "${Name}: Setup waited for the dummy (3 to 30 s)" "$waited s"
    Check ($inside.HasExited) "${Name}: the dummy had exited when Setup finished"
    $install = $r.Log.IndexOf('app-wait-test: install step reached')
    Check (($install -gt 0) -and ($install -gt $m.Index)) "${Name}: the install step comes after the wait"
    Check (-not (Test-LogNamesPid $r.Log $other.Id) -and -not (Test-LogNamesPid $r.Log $sibling.Id)) "${Name}: the outside dummies are never named"
    Check ((-not $other.HasExited) -and (-not $sibling.HasExited)) "${Name}: the outside dummies were still running when Setup finished"
}
Test-WaitsThenFinishes 'inside' $InsideDummy

# ---------------------------------------------------------------- 3. the same, started by the 8.3 short path

$shortBin = try { (New-Object -ComObject Scripting.FileSystemObject).GetFolder($Bin).ShortPath } catch { '' }
if ($shortBin -and ($shortBin -ne $Bin)) {
    Test-WaitsThenFinishes 'short' (Join-Path $shortBin 'cf-wait-dummy.exe')
}
else {
    Write-Host 'skip: short: this volume has no 8.3 short names'
}

# ---------------------------------------------------------------- 4. time-out

$stuck = Start-Dummy $InsideApp 75
Start-Sleep -Milliseconds 500
$r = Invoke-TestSetup 'timeout'
Check ($r.Code -ne 0) 'timeout: Setup stops with a non-zero exit code' "exit code $($r.Code)"
Check (($r.Ms -ge 59000) -and ($r.Ms -lt 75000)) 'timeout: Setup stopped after about 60 s' "$($r.Ms) ms"
Check (-not $stuck.HasExited) 'timeout: the app was not ended by Setup'
Check ($r.Log -match "CertiFried: still running from .+ after 6\d\.\d s: certifried-studio\.exe \(pid $($stuck.Id)\)") 'timeout: Setup logs what is still running at the time-out'
Check ($r.Log.Contains('app-wait-test: stopped; main exe running: 1')) "timeout: Setup knows the app's own exe is still running"
Check (-not $r.Log.Contains('app-wait-test: install step reached')) 'timeout: Setup never reached the install step'
$lines = [regex]::Matches($r.Log, "CertiFried: still running from the app folder: certifried-studio\.exe \(pid $($stuck.Id)\)").Count
Check (($lines -ge 8) -and ($lines -le 14)) 'timeout: the running process is logged about once per 5 s' "$lines lines in 60 s"

# ---------------------------------------------------------------- clean up (every dummy ends by itself)

foreach ($p in $script:Dummies) { $null = $p.WaitForExit(90000) }
Check (@($script:Dummies | Where-Object { -not $_.HasExited }).Count -eq 0) 'clean-up: every dummy ended by itself'
if ($Root -and $Root.StartsWith([System.IO.Path]::GetTempPath(), [System.StringComparison]::OrdinalIgnoreCase) -and (Split-Path -Leaf $Root) -like 'cf-app-wait-test-*') {
    Remove-Item -LiteralPath $Root -Recurse -Force
}

Write-Host 'PASS'
exit 0
