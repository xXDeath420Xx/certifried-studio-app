; CertiFried Studio: per-user installer, optionally for all users (Inno Setup 6.3 or newer, including 7.x).
;
; Build from the repo root:
;   iscc /DAppVersion=33.0.3-cf.14 /DPackageDir=out\package certifried\installer\certifried-studio.iss
; Output: out\installer\CertiFried-Studio-<AppVersion>-Setup.exe (unsigned).
; Relative paths in this script (PackageDir, OutputDir, LicenseFile, ...) are relative to the repo root.
;
; What it does, beyond copying the app:
;   - before anything else, waits (at most 60 s, never ending anything) for every process running from the install
;     folder to exit: the updater starts Setup while the app is still closing (app-wait.iss, Task 2.15);
;   - from then until it starts the app again, holds the "update installing" mutex, so an app opened during the update
;     quits at once (build rule U01); renames studio-engine and veyra-headless aside instead of deleting them, and puts
;     them back if the install stops part-way (update-guard.iss, 2026-12-14);
;   - wake-to-open Task 6b: right after taking that mutex, before the wait above, makes the wake listener
;     (bin\64bit\wake\certifried-wake.exe) of the install folder quit (asked first, ended only if it does not); after the
;     install, or when Setup stops after that, starts it again as the original user if its switch (the HKCU Run value
;     "CertiFried Studio wake") is on; the uninstaller quits it and removes that Run value (update-guard.iss);
;   - before installing, backs up %APPDATA%\certifried-studio-app to its backups\ folder (newest 5 kept),
;     without browser caches; if the backup fails, Setup stops and changes nothing (spec 10.7, R29);
;   - optionally copies stock OBS settings (basic\, global.ini, user.ini, plugin_config\ without browser
;     caches, scripts\) and points the copied scene collections at the copied scripts; OBS is only read;
;   - with /RELAUNCH=1 in a silent run (the certifried-bridge updater), starts the app again when done,
;     as the original (non-elevated) user (R29);
;   - keeps a copy of itself in updates\installed\<v>.exe (newest 3) and records its SHA-256 in
;     updates\installed\installed.json for the certifried-bridge updater's rollback check (R23);
;   - optionally registers the virtual camera with the packaged official .bat files (needs admin);
;   - warns, never blocks, when the Microsoft Visual C++ x64 runtime is missing or older than 14.44 (R24);
;   - Task 3.4: installs for all users into {autopf}\CertiFried Studio App (Program Files) when chosen in its dialog or
;     with /ALLUSERS; the updater of such an install passes /ALLUSERS and Setup asks for administrator rights;
;   - Task 4.3: the welcome page says what Windows SmartScreen shows for this unsigned Setup; the licence page shows the
;     licence section of certifried/README.md, then COPYING (no "Built on OBS Studio": certifried/BRANDING.md);
;     the uninstaller asks with a "Remove my settings" checkbox, unchecked by default, and when it is ticked (or a
;     silent uninstall has /REMOVESETTINGS=1) deletes exactly %APPDATA%\certifried-studio-app (remove-settings.iss).
; Folder copies use Windows' robocopy, which handles paths over 260 characters (the obs-browser profile
; goes deeper than that inside a backup).
; It never writes to %APPDATA%\obs-studio, %APPDATA%\CertiFried Studio or
; %LOCALAPPDATA%\Programs\CertiFried Studio (Electron Studio), and neither does the uninstaller.

#ifndef AppVersion
  #error Define the version: iscc /DAppVersion=<v> /DPackageDir=<dir> certifried\installer\certifried-studio.iss
#endif
#ifndef PackageDir
  #error Define the package folder: iscc /DAppVersion=<v> /DPackageDir=<dir> certifried\installer\certifried-studio.iss
#endif
#if Copy(AppVersion, 1, 1) == "v"
  #error AppVersion must not start with "v" (expected like 33.0.3-cf.14)
#endif
#if Pos("-cf.", AppVersion) == 0
  #error AppVersion must look like 33.0.3-cf.14
#endif

; What is copied from OBS Studio, shared with the first-run wizard (Task 4.1): CF_OBS_IMPORT_DIRS, CF_OBS_IMPORT_FILES,
; CF_BROWSER_CACHE_DIRS, each a list separated by "|".
#include "..\shared\obs-import-list.h"

#define RepoRoot AddBackslash(SourcePath) + "..\.."
#define CopyObsTask "Copy my OBS Studio settings (scenes, profiles, plugin settings). OBS Studio itself is not changed."
#define VirtualCamTask "Register the virtual camera (asks for administrator)"

[Setup]
AppId={{8F3C2A51-6B7D-4E2F-9A10-3C5D7E9B1F42}
; R25: "CertiFried Studio App", matching the Start menu group and the website, so it is never mistaken for Electron Studio
; ("CertiFried Studio", kept and maintained next to it; owner 2026-12-15). Until cf.151 it was "CertiFried Studio (new)";
; RemoveOldStartMenuGroup tidies that group after an update. Exe name and AppId unchanged.
AppName=CertiFried Studio App
AppVersion={#AppVersion}
AppVerName=CertiFried Studio App {#AppVersion}
AppPublisher=CertiFried
AppPublisherURL=https://github.com/xXDeath420Xx/certifried-studio-app
AppSupportURL=https://github.com/xXDeath420Xx/certifried-studio-app
AppUpdatesURL=https://github.com/xXDeath420Xx/certifried-studio-app/releases
VersionInfoVersion={#StringChange(AppVersion, "-cf.", ".")}
VersionInfoCompany=CertiFried
VersionInfoDescription=CertiFried Studio Setup
VersionInfoProductName=CertiFried Studio
VersionInfoProductTextVersion={#AppVersion}
SourceDir={#RepoRoot}
OutputDir=out\installer
OutputBaseFilename=CertiFried-Studio-{#AppVersion}-Setup
SetupIconFile=certifried\branding\app.ico
LicenseFile=COPYING
; Task 4.3: the welcome page carries the SmartScreen help (InitializeWizard sets its text).
DisableWelcomePage=no
PrivilegesRequired=lowest
; Task 3.4 (spec 10.1): an optional install for all users into Program Files, chosen in Setup's own dialog or with
; /ALLUSERS (Setup then asks Windows for administrator rights itself). Without it nothing changes: per-user, no prompt,
; %LOCALAPPDATA%\Programs\CertiFried Studio App ({autopf} is {userpf} then). The settings stay per-user
; (%APPDATA%\certifried-studio-app) in both modes. UsePreviousPrivileges=no: a silent run (the updater) installs per-user
; unless it says /ALLUSERS, so a PC with both installs never updates the other one.
PrivilegesRequiredOverridesAllowed=dialog commandline
UsePreviousPrivileges=no
DefaultDirName={autopf}\CertiFried Studio App
DefaultGroupName=CertiFried Studio App
DisableProgramGroupPage=yes
; Never the group a previous version made: an update from "CertiFried Studio (new)" moves to the new group.
UsePreviousGroup=no
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
; Final review I4: never close other programs. A silent run (the updater's) always lets Windows' Restart Manager close
; every program that holds a file Setup replaces (Inno's ClickThroughPages: silent installs close applications unless
; /NOCLOSEAPPLICATIONS), and with the virtual camera registered that is every program that listed cameras (Discord,
; browsers), which then do not come back. The app's own processes are waited for by app-wait.iss instead, and the
; virtual camera's DLLs have their own [Files] entries below.
CloseApplications=no
RestartApplications=no
; Never reuse the previous run's tasks: a silent update must not copy OBS settings again.
UsePreviousTasks=no
UninstallDisplayName=CertiFried Studio App {#AppVersion}
UninstallDisplayIcon={app}\bin\64bit\certifried-studio.exe
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
SetupLogging=yes
; Task 4.3 fix round 1: the uninstaller logs too (Settings > Apps starts it with /LOG; the Start menu shortcut passes
; /LOG itself), so "Remove my settings" can always say in the log why something was not removed.
UninstallLogging=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
; copyobs is listed twice with the same name; Setup shows the one whose Check is true, so the
; default is checked only on a first install (no settings folder yet) when stock OBS settings exist.
Name: "copyobs"; Description: "{#CopyObsTask}"; Check: CopyObsCheckedByDefault
Name: "copyobs"; Description: "{#CopyObsTask}"; Flags: unchecked; Check: CopyObsUncheckedByDefault
; Disabled with a note on the tasks page when a virtual camera is already registered (see CurPageChanged).
Name: "virtualcam"; Description: "{#VirtualCamTask}"; Flags: unchecked

[Files]
; Extracted by [Code] for the licence page; listed first because of solid compression.
Source: "certifried\README.md"; Flags: dontcopy
Source: "COPYING"; Flags: dontcopy
; The app. Debug symbols and the package bookkeeping files are not needed at runtime.
; portable_mode.txt is excluded so an installed copy never runs in portable mode, and the smoke tests' marker
; (certifried-smoke-test.txt, final review m9) so CF_SMOKE=1 never turns on test-only requests in an installed copy.
Source: "{#PackageDir}\*"; DestDir: "{app}"; Excludes: "*.pdb,\certifried-manifest.json,\.certifried-package-out,\portable_mode.txt,\config,\core\win-dshow\data\obs-virtualcam-module*.dll,\bin\64bit\certifried-smoke-test.txt"; Flags: ignoreversion recursesubdirs createallsubdirs
; Final review I4: the virtual camera's DShow filters. Once the camera is registered, every program that listed cameras
; (Discord, browsers) has one loaded. They are official OBS files with version resources, so without ignoreversion an
; unchanged version is skipped ("Same version. Skipping.") and never touched. A changed one that another program holds
; is kept for a later update (VirtualCamDllReplaceable logs it) instead of failing the update: a silent run answers
; Setup's suppressed Abort/Retry/Ignore box with Abort, and restartreplace needs administrator rights, which a per-user
; install does not have.
Source: "{#PackageDir}\core\win-dshow\data\obs-virtualcam-module64.dll"; DestDir: "{app}\core\win-dshow\data"; Check: VirtualCamDllReplaceable('obs-virtualcam-module64.dll')
Source: "{#PackageDir}\core\win-dshow\data\obs-virtualcam-module32.dll"; DestDir: "{app}\core\win-dshow\data"; Check: VirtualCamDllReplaceable('obs-virtualcam-module32.dll')

[Icons]
Name: "{group}\CertiFried Studio App"; Filename: "{app}\bin\64bit\certifried-studio.exe"; WorkingDir: "{app}\bin\64bit"
Name: "{group}\Uninstall CertiFried Studio App"; Filename: "{uninstallexe}"; Parameters: "/LOG"

[Run]
Filename: "{app}\bin\64bit\certifried-studio.exe"; WorkingDir: "{app}\bin\64bit"; Description: "{cm:LaunchProgram,CertiFried Studio App}"; Flags: nowait postinstall skipifsilent

; studio-engine is replaced as a whole on every install, so files of an older engine (node_modules in particular)
; never stay behind where Node's module lookup could still find them. veyra-headless likewise: Windows loads a DLL from
; the exe's folder first, so a DLL of an older Veyra build must not stay there (Task 5.3). They are no longer deleted by
; [InstallDelete], which Inno never undoes when Setup stops part-way (an update that stopped left the app without
; Veyra, 2026-12-14): update-guard.iss renames them aside at the install step and deletes them only once the install
; has finished, or puts them back.

[UninstallDelete]
; Files the app may create next to itself at runtime (for example Python __pycache__ folders).
; Safe because PrepareToInstall only allows an empty folder or an existing CertiFried Studio App folder.
Type: filesandordirs; Name: "{app}\bin"
Type: filesandordirs; Name: "{app}\core"
Type: filesandordirs; Name: "{app}\data"
Type: filesandordirs; Name: "{app}\obs-plugins"
Type: filesandordirs; Name: "{app}\studio-engine"
Type: filesandordirs; Name: "{app}\veyra-headless"
; Left only by a Setup that was ended mid-way (update-guard.iss).
Type: filesandordirs; Name: "{app}\studio-engine.cf-previous"
Type: filesandordirs; Name: "{app}\veyra-headless.cf-previous"
Type: dirifempty; Name: "{app}"

#include "app-wait.iss"
#include "update-guard.iss"
#include "remove-settings.iss"

[Code]
const
  ConfigFolderName = 'certifried-studio-app';
  { Logged when an update stops because the backup failed. The certifried-bridge updater looks for this exact
    text in the Setup log to tell the user why (kBackupFailedLogMarker in update-store.hpp). Keep both in sync. }
  BackupFailedLogMarker = 'CertiFried: update stopped: the settings backup failed';
  { Logged at the end of a finished install, before the app is restarted; the updater reads it as the end of
    the run (kSetupFinishedLogMarker in update-store.hpp). Keep both in sync. }
  SetupFinishedLogMarker = 'CertiFried: setup finished';
  KeepBackups = 5;
  KeepInstallers = 3;
  { CLSID_OBS_VirtualVideo: VIRTUALCAM_GUID in CMakePresets.json, compiled in through
    plugins/win-dshow/virtualcam-module/virtualcam-guid.h.in, and the key the packaged
    official virtualcam-install.bat checks. }
  VirtualCamClsidKey = 'SOFTWARE\Classes\CLSID\{A3FCE0F5-3493-419F-958A-ABA1250EC20B}';
  OurRegParentKey = 'Software\CertiFried';
  OurRegKey = 'Software\CertiFried\CertiFried Studio App';
  VirtualCamMarker = 'VirtualCamRegisteredByInstaller';
  VcRuntimeKey = 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64';
  VcMinMajor = 14;
  VcMinMinor = 44;
  VcRedistUrl = 'https://aka.ms/vs/17/release/vc_redist.x64.exe';

var
  { Decided once in InitializeSetup, before anything is written, so task defaults stay stable. }
  SettingsExistedAtStart: Boolean;
  ObsSettingsFound: Boolean;
  VirtualCamRegisteredAtStart: Boolean;
  { Uninstall only. }
  RemoveSettingsOnUninstall: Boolean;
  { RelaunchApp ran (so DeinitializeSetup does not start the app a second time). }
  AppRelaunched: Boolean;

{ ---------------------------------------------------------------- paths }

{ %APPDATA%; raises if it is empty or looks wrong, so nothing is ever written or deleted at a bad path. }
function UserAppData: String;
begin
  Result := RemoveBackslash(ExpandConstant('{userappdata}'));
  if Length(Result) < 4 then
    RaiseException('The user application data folder is not set.');
end;

function SettingsDir: String;
begin
  Result := UserAppData + '\' + ConfigFolderName;
end;

function ObsSettingsDir: String;
begin
  Result := UserAppData + '\obs-studio';
end;

function InstalledDir: String;
begin
  Result := SettingsDir + '\updates\installed';
end;

{ True when Path equals Dir or is inside it. Case-insensitive. }
function PathIsOrIsInside(const Path, Dir: String): Boolean;
var
  P, D: String;
begin
  P := AddBackslash(Path);
  D := AddBackslash(Dir);
  Result := CompareText(Copy(P, 1, Length(D)), D) = 0;
end;

{ ---------------------------------------------------------------- small helpers }

function YesNo(const B: Boolean): String;
begin
  if B then
    Result := 'yes'
  else
    Result := 'no';
end;

function IsDirEmptyOrMissing(const Dir: String): Boolean;
var
  FindRec: TFindRec;
begin
  Result := True;
  if not DirExists(Dir) then
    Exit;
  if FindFirst(AddBackslash(Dir) + '*', FindRec) then begin
    try
      repeat
        if (FindRec.Name <> '.') and (FindRec.Name <> '..') then begin
          Result := False;
          Exit;
        end;
      until not FindNext(FindRec);
    finally
      FindClose(FindRec);
    end;
  end;
end;

function IsLowerHex64(const S: String): Boolean;
var
  I: Integer;
begin
  Result := Length(S) = 64;
  if not Result then
    Exit;
  for I := 1 to 64 do
    if not (((S[I] >= '0') and (S[I] <= '9')) or ((S[I] >= 'a') and (S[I] <= 'f'))) then begin
      Result := False;
      Exit;
    end;
end;

{ Removes a run of 1 to 9 leading digits from S into N. }
function TakeNumber(var S: String; var N: Integer): Boolean;
var
  I: Integer;
begin
  I := 1;
  while (I <= Length(S)) and (S[I] >= '0') and (S[I] <= '9') do
    I := I + 1;
  Result := (I > 1) and (I <= 10);
  if Result then begin
    N := StrToInt(Copy(S, 1, I - 1));
    S := Copy(S, I, Length(S));
  end;
end;

{ Removes Lit from the start of S. }
function TakeText(var S: String; const Lit: String): Boolean;
begin
  Result := Copy(S, 1, Length(Lit)) = Lit;
  if Result then
    S := Copy(S, Length(Lit) + 1, Length(S));
end;

function ZeroPad(N: Integer): String;
begin
  Result := IntToStr(N);
  while Length(Result) < 10 do
    Result := '0' + Result;
end;

{ For <major>.<minor>.<patch>-cf.<n> (the only form the updater accepts, without "v"), sets Key to
  a string that sorts in version order and returns True. Anything else returns False. }
function VersionSortKey(const Version: String; var Key: String): Boolean;
var
  S: String;
  A, B, C, D: Integer;
begin
  S := Version;
  A := 0; B := 0; C := 0; D := 0;
  Result := TakeNumber(S, A) and TakeText(S, '.') and TakeNumber(S, B) and TakeText(S, '.')
    and TakeNumber(S, C) and TakeText(S, '-cf.') and TakeNumber(S, D) and (S = '');
  if Result then
    Key := ZeroPad(A) + '.' + ZeroPad(B) + '.' + ZeroPad(C) + '.' + ZeroPad(D);
end;

{ ---------------------------------------------------------------- folder copies (read-only on the source) }

function Quoted(const S: String): String;
begin
  Result := '"' + S + '"';
end;

{ The next item of a "|"-separated list (certifried/shared/obs-import-list.h), taken off the front of Rest. }
function NextListItem(var Rest: String): String;
var
  P: Integer;
begin
  P := Pos('|', Rest);
  if P = 0 then begin
    Result := Rest;
    Rest := '';
  end
  else begin
    Result := Copy(Rest, 1, P - 1);
    Delete(Rest, 1, P);
  end;
end;

{ "a|b c" -> "a" "b c": a shared list as robocopy /XD names, each quoted. }
function RoboNames(const List: String): String;
var
  Rest, Item: String;
begin
  Result := '';
  Rest := List;
  while Rest <> '' do begin
    Item := NextListItem(Rest);
    if Item <> '' then begin
      if Result <> '' then
        Result := Result + ' ';
      Result := Result + Quoted(Item);
    end;
  end;
end;

{ Copies SrcDir into DstDir (neither ends with a backslash) with robocopy: all subfolders, links and junctions
  skipped (/XJ), no retries (/R:0 /W:0), paths over 260 characters handled. ExtraArgs adds exclusions such as
  /XD. Robocopy only reads the source. Its output goes to the Setup log. True when robocopy ran and every file
  was copied (exit code below 8). }
function RoboCopyTree(const SrcDir, DstDir, ExtraArgs: String): Boolean;
var
  Params: String;
  ResultCode: Integer;
begin
  Params := Quoted(SrcDir) + ' ' + Quoted(DstDir) + ' /E /XJ /R:0 /W:0 /NP /NFL /NDL /NJH' + ExtraArgs;
  Log('robocopy ' + Params);
  if not ExecAndLogOutput(ExpandConstant('{sys}\robocopy.exe'), Params, '', SW_HIDE, ewWaitUntilTerminated,
     ResultCode, nil) then begin
    Log('robocopy did not run: ' + SysErrorMessage(ResultCode));
    Result := False;
  end
  else begin
    Log('robocopy exit code ' + IntToStr(ResultCode));
    Result := (ResultCode >= 0) and (ResultCode < 8);
  end;
end;

{ R29: folders inside the obs-browser (Chromium/CEF) profile that are never backed up or copied from OBS
  Studio, matched by name at any depth under plugin_config\obs-browser (robocopy /XD names). They are caches
  and downloaded browser components that Chromium rebuilds or fetches again: hundreds of MB, and the deepest
  paths in the settings folder. Everything else in the profile is kept, including cookies, Local Storage and
  IndexedDB, because those hold the logins of browser docks and are small. }
function BrowserExcludeDirs: String;
begin
  Result := RoboNames('{#CF_BROWSER_CACHE_DIRS}');
end;

{ Copies an obs-browser profile folder without the caches and downloaded components (BrowserExcludeDirs). }
function CopyBrowserProfile(const SrcDir, DstDir: String): Boolean;
begin
  Result := RoboCopyTree(SrcDir, DstDir, ' /XD ' + BrowserExcludeDirs);
end;

{ ---------------------------------------------------------------- detection }

function IsVirtualCamRegistered: Boolean;
begin
  Result := RegKeyExists(HKLM64, VirtualCamClsidKey) or RegKeyExists(HKLM32, VirtualCamClsidKey);
end;

{ Final review I4: [Files] Check of the virtual camera's DLLs. False, with a log line, when the installed copy is held by
  another program (a loaded DLL cannot be opened for writing): Setup then keeps it and replaces it at a later update,
  rather than closing that program (CloseApplications=no) or failing the whole update. True when it is free or not
  installed yet; Inno's version check then decides. }
function VirtualCamDllReplaceable(const FileName: String): Boolean;
var
  Path: String;
  Stream: TFileStream;
begin
  Result := True;
  Path := ExpandConstant('{app}\core\win-dshow\data\') + FileName;
  if not FileExists(Path) then
    Exit;
  try
    Stream := TFileStream.Create(Path, fmOpenReadWrite or fmShareExclusive);
    Stream.Free;
  except
    Result := False;
    Log('CertiFried: ' + Path + ' is in use by another program, so the installed copy is kept (it is replaced at a ' +
      'later update): ' + GetExceptionMessage);
  end;
end;

{ R24: Installed = 1 and Major.Minor >= 14.44 in either registry view. }
function VcRuntimeOk: Boolean;
var
  Installed, Major, Minor: Cardinal;
begin
  Installed := 0; Major := 0; Minor := 0;
  Result := RegQueryDWordValue(HKLM64, VcRuntimeKey, 'Installed', Installed)
    and RegQueryDWordValue(HKLM64, VcRuntimeKey, 'Major', Major)
    and RegQueryDWordValue(HKLM64, VcRuntimeKey, 'Minor', Minor)
    and (Installed = 1) and ((Major > VcMinMajor) or ((Major = VcMinMajor) and (Minor >= VcMinMinor)));
  if Result then
    Exit;
  Installed := 0; Major := 0; Minor := 0;
  Result := RegQueryDWordValue(HKLM32, VcRuntimeKey, 'Installed', Installed)
    and RegQueryDWordValue(HKLM32, VcRuntimeKey, 'Major', Major)
    and RegQueryDWordValue(HKLM32, VcRuntimeKey, 'Minor', Minor)
    and (Installed = 1) and ((Major > VcMinMajor) or ((Major = VcMinMajor) and (Minor >= VcMinMinor)));
end;

{ [Tasks] Check functions. }
function CopyObsCheckedByDefault: Boolean;
begin
  Result := ObsSettingsFound and not SettingsExistedAtStart;
end;

function CopyObsUncheckedByDefault: Boolean;
begin
  Result := ObsSettingsFound and SettingsExistedAtStart;
end;

{ ---------------------------------------------------------------- setup events }

function InitializeSetup: Boolean;
var
  Msg: String;
begin
  Result := True;
  SettingsExistedAtStart := DirExists(SettingsDir);
  ObsSettingsFound := DirExists(ObsSettingsDir);
  VirtualCamRegisteredAtStart := IsVirtualCamRegistered;
  Log('Settings folder exists: ' + YesNo(SettingsExistedAtStart) +
    ', OBS settings found: ' + YesNo(ObsSettingsFound) +
    ', virtual camera registered: ' + YesNo(VirtualCamRegisteredAtStart));

  if not VcRuntimeOk then begin
    Msg := 'CertiFried Studio needs the Microsoft Visual C++ Redistributable (x64), version 14.44 or newer, ' +
      'and it was not found on this PC.' + #13#10#13#10 +
      'Setup will continue, but CertiFried Studio may not start until it is installed. ' +
      'Download it from Microsoft:' + #13#10 + VcRedistUrl;
    if WizardSilent then
      Log('VC++ runtime check: ' + Msg)
    else
      MsgBox(Msg, mbInformation, MB_OK);
  end
  else
    Log('VC++ runtime check: OK');
end;

{ Task 4.3: the welcome page's text, with the SmartScreen help (spec: unsigned builds; the installer page says so
  plainly). The arrow is #$2192 so this script stays plain ASCII. }
function WelcomeText: String;
begin
  Result := 'This will install CertiFried Studio App {#AppVersion} on your computer.' + #13#10#13#10 +
    'Windows may show ''Windows protected your PC''. Click More info ' + #$2192 + ' Run anyway. ' +
    'CertiFried Studio is free and not code-signed.' + #13#10#13#10 +
    'It installs next to OBS Studio and CertiFried Studio for your own OBS, and changes neither of them.' + #13#10#13#10 +
    'Click Next to continue, or Cancel to exit Setup.';
end;

{ The licence page shows the licence section of certifried/README.md, then COPYING. }
function ReadmeLicenceSection(const Readme: String): String;
var
  P: Integer;
  Rest: String;
begin
  Result := '';
  P := Pos('## Licence', Readme);
  if P = 0 then
    Exit;
  Rest := Copy(Readme, P, Length(Readme));
  P := Pos(#10 + '## ', Rest);
  if P > 0 then
    Rest := Copy(Rest, 1, P - 1);
  Result := Trim(Rest);
end;

procedure InitializeWizard;
var
  ReadmeA, CopyingA: AnsiString;
  Readme, Copying, Notice, Text: String;
begin
  AppWaitInitializeWizard;
  WizardForm.WelcomeLabel2.Caption := WelcomeText;
  try
    ExtractTemporaryFile('README.md');
    ExtractTemporaryFile('COPYING');
    if LoadStringFromFile(ExpandConstant('{tmp}\README.md'), ReadmeA) and
       LoadStringFromFile(ExpandConstant('{tmp}\COPYING'), CopyingA) then begin
      Readme := ReadmeA;
      Copying := CopyingA;
      Notice := ReadmeLicenceSection(Readme);
      if Notice <> '' then begin
        // ISPP reads any line that starts with # as a directive, so no continuation line may start with #13.
        Text := Notice + #13#10#13#10 + '------------------------------------------------------------' + #13#10#13#10 +
          Copying;
        WizardForm.LicenseMemo.RTFText := Text;
      end;
    end;
  except
    Log('Licence notice not added: ' + GetExceptionMessage);
  end;
end;

{ Disables the virtual camera task, with a note, when one is already registered. Setup rebuilds the
  task list every time the page is shown, so this runs every time. }
procedure CurPageChanged(CurPageID: Integer);
var
  I: Integer;
begin
  if (CurPageID = wpSelectTasks) and VirtualCamRegisteredAtStart then
    for I := 0 to WizardForm.TasksList.Items.Count - 1 do
      if WizardForm.TasksList.ItemCaption[I] = '{#VirtualCamTask}' then begin
        WizardForm.TasksList.Checked[I] := False;
        WizardForm.TasksList.ItemEnabled[I] := False;
        WizardForm.TasksList.ItemCaption[I] := '{#VirtualCamTask}' +
          ' - not needed: a virtual camera is already registered on this PC (for example by OBS Studio)';
      end;
end;

{ R29: the certifried-bridge updater runs Setup with /SILENT (/VERYSILENT before cf.143) /RELAUNCH=1 after the app has
  closed, and expects the app back when Setup is done. Interactive runs keep the "Launch" checkbox of [Run] instead. }
function RelaunchRequested: Boolean;
begin
  Result := WizardSilent and (ExpandConstant('{param:RELAUNCH|0}') = '1');
end;

{ Starts the installed app without waiting. ExecAsOriginalUser: never elevated, even if Setup was. First releases the
  "update installing" mutex (update-guard.iss), which would make the app quit at once. }
procedure RelaunchApp;
var
  Exe: String;
  ResultCode: Integer;
begin
  UpdateGuardReleaseMutex;
  AppRelaunched := True;
  Exe := ExpandConstant('{app}\bin\64bit\certifried-studio.exe');
  if not FileExists(Exe) then begin
    Log('Not restarting the app: ' + Exe + ' not found');
    Exit;
  end;
  if ExecAsOriginalUser(Exe, '', ExtractFileDir(Exe), SW_SHOWNORMAL, ewNoWait, ResultCode) then
    Log('Restarted ' + Exe)
  else
    Log('Could not restart ' + Exe + ': ' + SysErrorMessage(ResultCode));
end;

{ Task 2.15: the updater starts Setup while the app is still closing; its browser docks and Studio's engine keep
  running for seconds and hold files the settings backup must copy. So before the backup, and before any file is
  replaced, Setup waits (AppWaitForExit: at most 60 s, never ending a process) for everything running from the install
  folder to exit. '' when nothing runs from it any more. When something still does: an interactive Setup asks to close
  CertiFried Studio (Retry/Cancel); a silent one stops the way a failed backup does (nothing changed, the updater's
  marker logged, the app started again with /RELAUNCH=1 unless the app itself is still running). }
function WaitForAppToExit(const AppDir: String): String;
var
  MainExe, StillRunning: String;
  MainExeRunning: Boolean;
begin
  Result := '';
  MainExe := AppDir + '\bin\64bit\certifried-studio.exe';
  while not AppWaitForExit(AppDir, MainExe, StillRunning, MainExeRunning) do begin
    if not WizardSilent then
      if MsgBox('CertiFried Studio is still running or still closing (' + StillRunning + ').' + #13#10#13#10 +
         'Quit CertiFried Studio (File > Exit, or Exit in the tray icon''s menu), then click Retry. Cancel stops ' +
         'Setup without changing anything.',
         mbError, MB_RETRYCANCEL) = IDRETRY then begin
        Log('CertiFried: the user chose to wait again');
        Continue;
      end;
    Result := 'CertiFried Studio is still running (' + StillRunning + '), so Setup stopped without changing ' +
      'anything. Quit CertiFried Studio (File > Exit, or Exit in the tray icon''s menu) and run Setup again.';
    Log('CertiFried: update stopped: the app''s processes did not exit within ' + IntToStr(AppWaitTimeoutMs div 1000) +
      ' s; nothing was changed');
    Log(BackupFailedLogMarker);
    if RelaunchRequested then begin
      if MainExeRunning then
        Log('Not restarting the app: ' + MainExe + ' is still running')
      else
        RelaunchApp;
    end;
    Exit;
  end;
end;

{ Refuses install folders that belong to something else, so the uninstaller's cleanup stays inside our own files. }
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  AppDir: String;
begin
  Result := '';
  AppDir := RemoveBackslash(ExpandConstant('{app}'));
  if PathIsOrIsInside(AppDir, UserAppData + '\obs-studio') or
     PathIsOrIsInside(AppDir, UserAppData + '\CertiFried Studio') or
     PathIsOrIsInside(AppDir, SettingsDir) or
     PathIsOrIsInside(AppDir, RemoveBackslash(ExpandConstant('{localappdata}')) + '\Programs\CertiFried Studio') then
    Result := 'CertiFried Studio App cannot be installed into ' + AppDir +
      ' because that folder belongs to OBS Studio, Electron CertiFried Studio or the CertiFried Studio settings. ' +
      'Go back and choose another folder.'
  else if not IsDirEmptyOrMissing(AppDir) and not FileExists(AppDir + '\bin\64bit\certifried-studio.exe') then
    Result := 'The folder ' + AppDir + ' already contains other files. ' +
      'Go back and choose an empty folder, or the folder of an existing CertiFried Studio App install.'
  else begin
    { From here until the app is started again (or Setup ends), an app opened by the user quits at once. }
    UpdateGuardHoldMutex;
    { The wake listener runs from the app folder and would otherwise be waited for (and then stop the update): it is
      asked to quit, and ended only if it does not. It is started again after the install, or when Setup ends. }
    UpdateGuardQuitWakeListener(AppDir);
    Result := WaitForAppToExit(AppDir);
  end;
  if Result <> '' then begin
    Log('PrepareToInstall: ' + Result);
    UpdateGuardReleaseMutex;
  end;
end;

function IsDigitAt(const S: String; const I: Integer): Boolean;
begin
  Result := (I <= Length(S)) and (S[I] >= '0') and (S[I] <= '9');
end;

{ True for <yyyy-mm-dd_hhnnss>-before-<v> and <yyyy-mm-dd_hhnnss>-before-<v>-<n>, the names BackupSettings makes. }
function IsBackupName(const Name: String): Boolean;
var
  I: Integer;
begin
  Result := (Length(Name) > 25) and (Pos('\', Name) = 0) and (Pos('/', Name) = 0) and
    (Copy(Name, 5, 1) = '-') and (Copy(Name, 8, 1) = '-') and (Copy(Name, 11, 1) = '_') and
    (Copy(Name, 18, 8) = '-before-');
  if not Result then
    Exit;
  for I := 1 to 17 do
    if (I <> 5) and (I <> 8) and (I <> 11) and not IsDigitAt(Name, I) then begin
      Result := False;
      Exit;
    end;
end;

{ Final review I5: the backups keep-5 pruning may delete: <stamp>-before-<x.y.z>-cf.<n>[-<k>] (this installer's) and
  <stamp>-before-first-run[-<k>] (the app's first-run wizard). Every other -before-<name> backup is a milestone (Studio's
  import, the Veyra switch-over, ...): a restore point of a one-time change, never pruned and not counted. The same rule
  as the bridge's isPrunableBackupName (firstrun-rules.hpp); keep both in sync. }
function IsRepeatSuffix(const S: String): Boolean;
var
  T: String;
  N: Integer;
begin
  T := S;
  if T = '' then
    Result := True
  else
    Result := TakeText(T, '-') and TakeNumber(T, N) and (T = '');
end;

function IsPrunableBackupName(const Name: String): Boolean;
var
  S: String;
  N: Integer;
begin
  Result := IsBackupName(Name);
  if not Result then
    Exit;
  S := Copy(Name, 26, Length(Name));
  if TakeText(S, 'first-run') then
    Result := IsRepeatSuffix(S)
  else
    Result := TakeNumber(S, N) and TakeText(S, '.') and TakeNumber(S, N) and TakeText(S, '.') and
      TakeNumber(S, N) and TakeText(S, '-cf.') and TakeNumber(S, N) and IsRepeatSuffix(S);
end;

function BackupsDir: String;
begin
  Result := SettingsDir + '\backups';
end;

{ Deletes one backup folder: only a direct child of backups\ with a backup name. DelTree first; what it
  leaves (paths over 260 characters) is removed with cmd's rd and the \\?\ prefix. }
procedure DeleteBackupFolder(const Name: String);
var
  Dir: String;
  ResultCode: Integer;
begin
  if not IsBackupName(Name) then begin
    Log('Not deleting ' + Name + ': not a backup folder name');
    Exit;
  end;
  Dir := BackupsDir + '\' + Name;
  if DelTree(Dir, True, True, True) or not DirExists(Dir) then
    Exit;
  Log('DelTree left part of ' + Dir + '; removing the rest with rd');
  Exec(ExpandConstant('{cmd}'), '/C rd /S /Q "\\?\' + Dir + '"', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  if DirExists(Dir) then
    Log('Could not fully remove ' + Dir);
end;

{ Keeps the newest Keep prunable backups (IsPrunableBackupName: versions and first-run); milestone backups are never
  deleted and do not count (final review I5). Names start with the yyyy-mm-dd_hhnnss stamp and a same-second repeat
  only appends -<n>, so name order is age order. }
procedure PruneBackups(const Keep: Integer);
var
  FindRec: TFindRec;
  Names: TStringList;
  I: Integer;
begin
  Names := TStringList.Create;
  try
    if FindFirst(BackupsDir + '\*', FindRec) then begin
      try
        repeat
          if ((FindRec.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0) and
             ((FindRec.Attributes and FILE_ATTRIBUTE_REPARSE_POINT) = 0) and
             IsPrunableBackupName(FindRec.Name) then
            Names.Add(FindRec.Name);
        until not FindNext(FindRec);
      finally
        FindClose(FindRec);
      end;
    end;
    Names.Sort;
    for I := 0 to Names.Count - Keep - 1 do begin
      Log('Removing old backup ' + Names[I]);
      DeleteBackupFolder(Names[I]);
    end;
  finally
    Names.Free;
  end;
end;

{ Ruling R12: Studio's files that are never backed up, as robocopy /XD full paths: studio\voice\models and
  every studio\voice\cuda-* folder (voice models and the CUDA runtime, downloaded again when needed: ~1.4 GB)
  and studio\logs. Only those exact folders; a folder of the same name anywhere else is still backed up. }
function StudioExcludeDirs: String;
var
  Voice: String;
  FindRec: TFindRec;
begin
  Voice := SettingsDir + '\studio\voice';
  Result := ' ' + Quoted(Voice + '\models') + ' ' + Quoted(SettingsDir + '\studio\logs');
  if FindFirst(Voice + '\cuda-*', FindRec) then begin
    try
      repeat
        if (FindRec.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0 then
          Result := Result + ' ' + Quoted(Voice + '\' + FindRec.Name);
      until not FindNext(FindRec);
    finally
      FindClose(FindRec);
    end;
  end;
end;

{ Copies the settings folder to backups\<yyyy-mm-dd_hhnnss>-before-<v>\ (-2, -3, ... appended on a
  same-second repeat), without: backups\, updates\ (kept installers, the updater's Setup log), logs\,
  crashes\, profiler_data\, the updater's pending download, the obs-browser caches (BrowserExcludeDirs) and
  Studio's downloaded voice files and logs (StudioExcludeDirs, R12).
  Prunes to the newest KeepBackups (versions and first-run; milestone backups stay) only when the copy succeeded; an
  incomplete copy is deleted instead of being counted. Returns False if the copy failed. }
function BackupSettings: Boolean;
var
  Base, Name, Dst, Browser, Excludes: String;
  N: Integer;
begin
  Result := True;
  if not DirExists(SettingsDir) then begin
    Log('No settings folder yet; no backup needed');
    Exit;
  end;
  Base := GetDateTimeString('yyyy/mm/dd_hhnnss', '-', ':') + '-before-{#AppVersion}';
  Name := Base;
  N := 2;
  while DirExists(BackupsDir + '\' + Name) or FileExists(BackupsDir + '\' + Name) do begin
    Name := Base + '-' + IntToStr(N);
    N := N + 1;
  end;
  Dst := BackupsDir + '\' + Name;
  Browser := SettingsDir + '\plugin_config\obs-browser';
  Excludes := ' /XD ' + Quoted(SettingsDir + '\backups') + ' ' + Quoted(SettingsDir + '\updates') + ' ' +
    Quoted(SettingsDir + '\logs') + ' ' + Quoted(SettingsDir + '\crashes') + ' ' +
    Quoted(SettingsDir + '\profiler_data') + ' ' + Quoted(SettingsDir + '\plugin_config\certifried-bridge\pending') +
    ' ' + Quoted(Browser) + StudioExcludeDirs;
  Log('Backing up ' + SettingsDir + ' to ' + Dst);
  Result := ForceDirectories(BackupsDir) and RoboCopyTree(SettingsDir, Dst, Excludes);
  if Result and DirExists(Browser) then
    Result := CopyBrowserProfile(Browser, Dst + '\plugin_config\obs-browser');
  if Result then
    PruneBackups(KeepBackups)
  else begin
    Log('The backup is incomplete; removing it and keeping the older backups: ' + Name);
    DeleteBackupFolder(Name);
  end;
end;

function ForwardSlashes(const S: String): String;
begin
  Result := S;
  StringChangeEx(Result, '\', '/', True);
end;

{ True when Line holds a "path" value that looks like an OBS script (*.lua or *.py). OBS saves each loaded
  script as "path": "<file>" in the scripts-tool module of a scene collection. }
function IsScriptPathLine(const Line: String): Boolean;
var
  L: String;
begin
  L := LowerCase(Line);
  Result := (Pos('"path": "', L) > 0) and ((Pos('.lua"', L) > 0) or (Pos('.py"', L) > 0));
end;

{ R29(d): a copied scene collection still loads its scripts from stock OBS's %APPDATA%\obs-studio\scripts\.
  Once scripts\ is copied, this points those paths at the copy. It is a plain prefix swap, done only where it
  is unambiguous: the exact text "<%APPDATA% with forward slashes>/obs-studio/scripts/ right after a JSON
  string's opening quote (OBS saves script paths with forward slashes), and only in the collections this run
  copied: the top-level *.json files of SrcScenesDir (stock OBS), rewritten under the same name in
  DstScenesDir. Collections that were only in CertiFried Studio's folder, *.json.bak files and every other
  path are left unchanged. Files are read and written as UTF-8 (OBS writes UTF-8 JSON); a file is rewritten
  only if a path changed. LeftAlone counts script paths in those collections that still point elsewhere
  (for example into OBS Studio's install folder), so the user can be told. }
procedure PointScriptsAtCopy(const SrcScenesDir, DstScenesDir: String; var LeftAlone: Integer);
var
  FindRec: TFindRec;
  Lines: TArrayOfString;
  OldPrefix, NewPrefix, Path, Line: String;
  I, N, Changed: Integer;
begin
  LeftAlone := 0;
  OldPrefix := '"' + ForwardSlashes(UserAppData) + '/obs-studio/scripts/';
  NewPrefix := '"' + ForwardSlashes(UserAppData) + '/' + ConfigFolderName + '/scripts/';
  if not FindFirst(SrcScenesDir + '\*.json', FindRec) then
    Exit;
  try
    repeat
      Path := DstScenesDir + '\' + FindRec.Name;
      if ((FindRec.Attributes and FILE_ATTRIBUTE_DIRECTORY) = 0) and
         (CompareText(ExtractFileExt(FindRec.Name), '.json') = 0) and FileExists(Path) then begin
        if not LoadStringsFromFile(Path, Lines) then
          Log('Script paths not checked (could not read): ' + Path)
        else begin
          Changed := 0;
          for I := 0 to GetArrayLength(Lines) - 1 do begin
            Line := Lines[I];
            N := StringChangeEx(Line, OldPrefix, NewPrefix, True);
            if N > 0 then begin
              Lines[I] := Line;
              Changed := Changed + N;
            end
            else if IsScriptPathLine(Line) then begin
              LeftAlone := LeftAlone + 1;
              Log('Script path left unchanged (not in OBS Studio''s scripts folder) in ' + Path + ': ' + Trim(Line));
            end;
          end;
          if Changed = 0 then
            Log('No script paths into OBS Studio''s scripts folder in ' + Path)
          else if SaveStringsToUTF8FileWithoutBOM(Path, Lines, False) then
            Log('Pointed ' + IntToStr(Changed) + ' script path(s) at the copied scripts folder in ' + Path)
          else
            Log('Could not save ' + Path + '; its script paths still point into OBS Studio''s folder');
        end;
      end;
    until not FindNext(FindRec);
  finally
    FindClose(FindRec);
  end;
end;

{ Copies (never moves) stock OBS settings into the settings folder. Only reads %APPDATA%\obs-studio. The folders and
  files are the shared lists CF_OBS_IMPORT_DIRS and CF_OBS_IMPORT_FILES (certifried/shared/obs-import-list.h), which the
  first-run wizard copies too; plugin_config\obs-browser is copied on its own, without the browser caches. }
procedure CopyObsSettings;
var
  Src, Dst, Rest, Item, Extra: String;
  Ok, BasicOk, ScriptsOk, ItemOk: Boolean;
  LeftAlone: Integer;
begin
  LeftAlone := 0;
  Src := ObsSettingsDir;
  Dst := SettingsDir;
  if not DirExists(Src) then begin
    Log('No OBS Studio settings to copy');
    Exit;
  end;
  Log('Copying OBS Studio settings from ' + Src + ' to ' + Dst);
  Ok := ForceDirectories(Dst);
  BasicOk := False;
  ScriptsOk := False;
  Rest := '{#CF_OBS_IMPORT_DIRS}';
  while Rest <> '' do begin
    Item := NextListItem(Rest);
    if (Item <> '') and DirExists(Src + '\' + Item) then begin
      Extra := '';
      if CompareText(Item, 'plugin_config') = 0 then
        Extra := ' /XD ' + Quoted(Src + '\plugin_config\obs-browser');
      ItemOk := RoboCopyTree(Src + '\' + Item, Dst + '\' + Item, Extra);
      Ok := ItemOk and Ok;
      if CompareText(Item, 'basic') = 0 then
        BasicOk := ItemOk;
      if CompareText(Item, 'scripts') = 0 then
        ScriptsOk := ItemOk;
    end;
  end;
  Rest := '{#CF_OBS_IMPORT_FILES}';
  while Rest <> '' do begin
    Item := NextListItem(Rest);
    if (Item <> '') and FileExists(Src + '\' + Item) then
      Ok := FileCopy(Src + '\' + Item, Dst + '\' + Item, False) and Ok;
  end;
  if DirExists(Src + '\plugin_config\obs-browser') then
    Ok := CopyBrowserProfile(Src + '\plugin_config\obs-browser', Dst + '\plugin_config\obs-browser') and Ok;
  if ScriptsOk and BasicOk then
    PointScriptsAtCopy(Src + '\basic\scenes', Dst + '\basic\scenes', LeftAlone);
  { Task 4.1 (ruling C1): with OBS Studio's user.ini copied, the app's first start is not OBS's first run, so the app's
    first-run wizard reads this mark and opens once without its own OBS copy (the PC tier and hybrid MP4 offers). }
  if not ForceDirectories(Dst + '\plugin_config\certifried-bridge') or
     not SaveStringToFile(Dst + '\plugin_config\certifried-bridge\setup-copied-obs',
       'OBS Studio settings copied by Setup {#AppVersion}' + #13#10, False) then
    Log('Could not mark the OBS Studio copy for the first-run wizard');
  if not Ok then begin
    Log('Some OBS Studio settings could not be copied');
    SuppressibleMsgBox('Some OBS Studio settings could not be copied. The details are in the Setup log.',
      mbInformation, MB_OK, IDOK);
  end;
  { R29(d) note: scripts outside OBS Studio's scripts folder are still loaded from where they are. }
  if LeftAlone > 0 then begin
    Log('CertiFried: ' + IntToStr(LeftAlone) + ' script path(s) outside OBS Studio''s scripts folder were left unchanged');
    SuppressibleMsgBox('Your copied scene collections load ' + IntToStr(LeftAlone) + ' script(s) from outside ' +
      'OBS Studio''s scripts folder (for example from OBS Studio''s install folder). CertiFried Studio keeps ' +
      'loading them from there, so they stop working if those files are removed. The Setup log lists them.',
      mbInformation, MB_OK, IDOK);
  end;
end;

// installed.json value for Version, or '' when there is no well-formed record. The file maps
// "<version>" to "<64 lowercase hex>" in one JSON object; versions and hex digits never need escaping.
function ExistingRecord(const Json, Version: String): String;
var
  P: Integer;
  Rest: String;
begin
  Result := '';
  P := Pos('"' + Version + '"', Json);
  if P = 0 then
    Exit;
  Rest := TrimLeft(Copy(Json, P + Length(Version) + 2, Length(Json)));
  if Copy(Rest, 1, 1) <> ':' then
    Exit;
  Rest := TrimLeft(Copy(Rest, 2, Length(Rest)));
  if Copy(Rest, 1, 1) <> '"' then
    Exit;
  Rest := Copy(Rest, 2, Length(Rest));
  if Pos('"', Rest) <> 65 then
    Exit;
  Rest := LowerCase(Copy(Rest, 1, 64));
  if IsLowerHex64(Rest) then
    Result := Rest;
end;

{ Keeps the newest KeepInstallers <version>.exe files (and always the current one), deletes the rest,
  and rewrites installed.json with records for the kept files only (R23). The current version's record
  is CurrentHash; other records are carried over from the old file and never recomputed, so a copy
  that changed since it was kept stays unverifiable. }
procedure PruneInstallersAndWriteRecords(const Dir, CurrentVersion, CurrentHash: String);
var
  FindRec: TFindRec;
  Sorted: TStringList;
  OldJsonA: AnsiString;
  OldJson, Stem, Key, Hash, Json, JsonPath, TmpPath: String;
  I, P, Entries: Integer;
begin
  OldJson := '';
  JsonPath := Dir + '\installed.json';
  if LoadStringFromFile(JsonPath, OldJsonA) then
    OldJson := OldJsonA;

  Sorted := TStringList.Create;
  try
    { "<sort key>|<version>" for every <version>.exe with a valid version name; others are left alone. }
    if FindFirst(Dir + '\*.exe', FindRec) then begin
      try
        repeat
          if (FindRec.Attributes and FILE_ATTRIBUTE_DIRECTORY) = 0 then begin
            Stem := Copy(FindRec.Name, 1, Length(FindRec.Name) - 4);
            if (CompareText(Copy(FindRec.Name, Length(FindRec.Name) - 3, 4), '.exe') = 0) and
               VersionSortKey(Stem, Key) then
              Sorted.Add(Key + '|' + Stem);
          end;
        until not FindNext(FindRec);
      finally
        FindClose(FindRec);
      end;
    end;
    Sorted.Sort;

    Json := '{';
    Entries := 0;
    { Newest first. }
    for I := Sorted.Count - 1 downto 0 do begin
      P := Pos('|', Sorted[I]);
      Stem := Copy(Sorted[I], P + 1, Length(Sorted[I]));
      if (I < Sorted.Count - KeepInstallers) and (Stem <> CurrentVersion) then begin
        Log('Removing old kept installer ' + Stem + '.exe');
        if not DeleteFile(Dir + '\' + Stem + '.exe') then
          Log('Could not delete ' + Dir + '\' + Stem + '.exe');
      end
      else begin
        if Stem = CurrentVersion then
          Hash := CurrentHash
        else
          Hash := ExistingRecord(OldJson, Stem);
        if IsLowerHex64(Hash) then begin
          if Entries > 0 then
            Json := Json + ',';
          Json := Json + #13#10 + '  "' + Stem + '": "' + Hash + '"';
          Entries := Entries + 1;
        end
        else
          Log('No installed.json record kept for ' + Stem + '.exe');
      end;
    end;
    if Entries > 0 then
      Json := Json + #13#10;
    Json := Json + '}' + #13#10;
  finally
    Sorted.Free;
  end;

  TmpPath := JsonPath + '.tmp';
  if not SaveStringToFile(TmpPath, Json, False) then begin
    Log('Could not write ' + TmpPath);
    Exit;
  end;
  if FileExists(JsonPath) and not DeleteFile(JsonPath) then begin
    Log('Could not replace ' + JsonPath);
    DeleteFile(TmpPath);
    Exit;
  end;
  if not RenameFile(TmpPath, JsonPath) then
    Log('Could not rename ' + TmpPath + ' to ' + JsonPath)
  else
    Log('Wrote ' + JsonPath);
end;

{ Keeps a copy of this installer as updates\installed\<v>.exe for rollback, and records its hash. }
procedure KeepInstallerCopy;
var
  Dir, Src, Dst, Hash: String;
begin
  Dir := InstalledDir;
  if not ForceDirectories(Dir) then begin
    Log('Could not create ' + Dir);
    Exit;
  end;
  Src := ExpandConstant('{srcexe}');
  Dst := Dir + '\{#AppVersion}.exe';
  if CompareText(ExpandFileName(Src), ExpandFileName(Dst)) = 0 then
    Log('Running from the kept copy ' + Dst + '; not copying it over itself')
  else if not FileCopy(Src, Dst, False) then begin
    Log('Could not copy ' + Src + ' to ' + Dst);
    Exit;
  end;
  try
    Hash := LowerCase(GetSHA256OfFile(Dst));
  except
    Log('Could not hash ' + Dst + ': ' + GetExceptionMessage);
    Exit;
  end;
  PruneInstallersAndWriteRecords(Dir, '{#AppVersion}', Hash);
end;

{ Runs one of the official virtualcam .bat files elevated (UAC prompt) and waits for it.
  The .bat ends with "pause", so it is run as: cmd.exe /S /C "echo.| "<bat>""
  /S makes cmd strip exactly the first and the last quote of everything after /C, leaving
  echo.| "<bat>"  -- the quoted path survives spaces, and pause reads the piped empty line. }
function RunVirtualCamBatElevated(const Bat: String; var ErrorCode: Integer): Boolean;
begin
  Result := ShellExec('runas', ExpandConstant('{cmd}'), '/S /C "echo.| "' + Bat + '""',
    ExtractFileDir(Bat), SW_HIDE, ewWaitUntilTerminated, ErrorCode);
end;

procedure RegisterVirtualCam;
var
  Bat: String;
  ErrorCode: Integer;
begin
  if VirtualCamRegisteredAtStart then begin
    Log('A virtual camera is already registered; not registering it again');
    Exit;
  end;
  Bat := ExpandConstant('{app}\core\win-dshow\data\virtualcam-install.bat');
  if not FileExists(Bat) then begin
    Log('Not found: ' + Bat);
    Exit;
  end;
  { The official .bat checks for admin and registers both DLLs with regsvr32. }
  if not RunVirtualCamBatElevated(Bat, ErrorCode) then
    Log('Virtual camera registration did not run: ' + SysErrorMessage(ErrorCode))
  else if IsVirtualCamRegistered then begin
    RegWriteDWordValue(HKCU, OurRegKey, VirtualCamMarker, 1);
    Log('Virtual camera registered');
    Exit;
  end
  else
    Log('Virtual camera registration ran, but the camera is not registered');
  SuppressibleMsgBox('The virtual camera was not registered. You can register it later by running ' +
    Bat + ' as administrator.', mbInformation, MB_OK, IDOK);
end;

{ Until cf.151 the Start menu group was "CertiFried Studio (new)" with "CertiFried Studio" and "Uninstall CertiFried
  Studio" in it. After an update has finished (ssPostInstall, so a stopped update keeps the old shortcuts), remove those
  two shortcuts and the group if nothing else is in it. Only this install mode's group (autoprograms); a file the user
  put there keeps the group. }
procedure RemoveOldStartMenuGroup;
var
  Dir: String;
begin
  Dir := ExpandConstant('{autoprograms}\CertiFried Studio (new)');
  if (CompareText(Dir, ExpandConstant('{group}')) = 0) or not DirExists(Dir) then
    Exit;
  DeleteFile(Dir + '\CertiFried Studio.lnk');
  DeleteFile(Dir + '\Uninstall CertiFried Studio.lnk');
  if RemoveDir(Dir) then
    Log('CertiFried: removed the old Start menu group ' + Dir)
  else
    Log('CertiFried: kept the old Start menu group (other files are in it): ' + Dir);
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssInstall then begin
    { Spec 10.7: never install without a backup. Abort here (before any file is installed) ends Setup with
      exit code 3 and leaves the installed version as it was. }
    if not BackupSettings then begin
      Log(BackupFailedLogMarker);
      SuppressibleMsgBox('Setup could not back up your CertiFried Studio settings (' + SettingsDir + '), ' +
        'so it stopped without changing anything.' + #13#10#13#10 +
        'Quit CertiFried Studio (File > Exit, or Exit in the tray icon''s menu) and close any program that may be ' +
        'using that folder, then run Setup again. ' +
        'The details are in the Setup log.', mbError, MB_OK, IDOK);
      if RelaunchRequested then
        RelaunchApp;
      Abort;
    end;
    { update-guard.iss: studio-engine and veyra-headless are renamed aside, not deleted, so they can be put back if
      the install stops part-way. If one cannot be renamed, nothing has changed yet: stop like a failed backup does
      (without its marker: the updater then says only that the update did not finish). }
    if not UpdateGuardSetAsideFolders(ExpandConstant('{app}')) then begin
      SuppressibleMsgBox('Setup could not replace a folder of CertiFried Studio, so it stopped without changing ' +
        'anything. Quit CertiFried Studio (File > Exit, or Exit in the tray icon''s menu), then run Setup again. ' +
        'The details are in the Setup log.',
        mbError, MB_OK, IDOK);
      if RelaunchRequested then
        RelaunchApp;
      Abort;
    end;
    { The updater's run shows only this progress window (/SILENT): say what it is and that the app comes back. }
    if RelaunchRequested then begin
      WizardForm.Caption := 'Updating CertiFried Studio';
      WizardForm.PageNameLabel.Caption := 'Updating CertiFried Studio to {#AppVersion}';
      WizardForm.PageDescriptionLabel.Caption := 'CertiFried Studio starts again by itself when this is done.';
    end;
    if WizardIsTaskSelected('copyobs') then
      CopyObsSettings;
  end
  else if CurStep = ssPostInstall then begin
    UpdateGuardFinishInstall;
    { The wake listener is started again when its switch is on (as the original user, never elevated). }
    UpdateGuardStartWakeListener(ExpandConstant('{app}'), 'after the install');
    RemoveOldStartMenuGroup;
    KeepInstallerCopy;
    if WizardIsTaskSelected('virtualcam') then
      RegisterVirtualCam;
  end
  else if CurStep = ssDone then begin
    Log(SetupFinishedLogMarker + ': installed {#AppVersion}');
    if RelaunchRequested then
      RelaunchApp;
  end;
end;

{ True when certifried-studio.exe of AppDir runs (for example opened by the user from an older version, which does not
  look for the update mutex). False when the process list cannot be read. }
function MainExeIsRunning(const AppDir: String): Boolean;
var
  Prefixes: TArrayOfString;
  List: TAppWaitProcesses;
  MainExe: String;
  I: Integer;
begin
  Result := False;
  MainExe := AppDir + '\bin\64bit\certifried-studio.exe';
  AppWaitPrefixes(AppDir, Prefixes);
  if not AppWaitList(Prefixes, AppWaitGetCurrentProcessId, ExpandConstant('{srcexe}'), List) then
    Exit;
  for I := 0 to GetArrayLength(List) - 1 do
    if AppWaitSameFile(List[I].Path, MainExe) then
      Result := True;
end;

{ Setup is ending, also after an install that stopped part-way (Inno has rolled back what it could by now): put the
  set-aside folders back, release the update mutex, and with /RELAUNCH=1 start the app again if nothing else did. }
procedure DeinitializeSetup;
var
  AppDir: String;
begin
  UpdateGuardSetupEnding;
  if not RelaunchRequested or AppRelaunched or not UpdateGuardInstallStarted or UpdateGuardInstallFinished then
    Exit;
  AppDir := RemoveBackslash(ExpandConstant('{app}'));
  if MainExeIsRunning(AppDir) then
    Log('Not restarting the app after the stopped install: it is already running')
  else
    RelaunchApp;
end;

{ ---------------------------------------------------------------- uninstall events }

{ Unregisters the virtual camera only if this installer registered it and it still points into this app.
  The marker is removed only once the CLSID is verifiably gone; then the empty keys are cleaned up. }
procedure UnregisterVirtualCamIfOurs;
var
  Marker: Cardinal;
  Server, AppDir, Bat: String;
  ErrorCode: Integer;
begin
  Marker := 0;
  if not RegQueryDWordValue(HKCU, OurRegKey, VirtualCamMarker, Marker) or (Marker <> 1) then
    Exit;
  AppDir := RemoveBackslash(ExpandConstant('{app}'));
  Server := '';
  if not IsVirtualCamRegistered then
    Log('The virtual camera is no longer registered; nothing to unregister')
  else if UninstallSilent then
    { Unregistering needs a UAC prompt, which a silent uninstall must not show. }
    Log('Silent uninstall: not unregistering the virtual camera (needs administrator); keeping the marker')
  else if RegQueryStringValue(HKLM64, VirtualCamClsidKey + '\InprocServer32', '', Server) and
     not PathIsOrIsInside(Server, AppDir) then
    Log('The virtual camera now belongs to another program (' + Server + '); leaving it registered')
  else begin
    Bat := AppDir + '\core\win-dshow\data\virtualcam-uninstall.bat';
    if not FileExists(Bat) then
      Log('Not found: ' + Bat)
    else if not RunVirtualCamBatElevated(Bat, ErrorCode) then
      Log('Virtual camera unregistration did not run: ' + SysErrorMessage(ErrorCode));
  end;
  if IsVirtualCamRegistered then
    Log('The virtual camera is still registered; keeping the marker')
  else begin
    RegDeleteValue(HKCU, OurRegKey, VirtualCamMarker);
    RegDeleteKeyIfEmpty(HKCU, OurRegKey);
    RegDeleteKeyIfEmpty(HKCU, OurRegParentKey);
    Log('Virtual camera unregistered; marker removed');
  end;
end;

{ Task 4.3: only ever %APPDATA%\certifried-studio-app, from the real per-user %APPDATA% (remove-settings.iss refuses
  an empty one, a drive root and anything that does not end in \certifried-studio-app, and logs why). }
procedure RemoveSettingsFolder;
var
  Note, LogPath: String;
begin
  RemoveSettingsFolderIn(ExpandConstant('{userappdata}'), Note);
  if (Note <> '') and not UninstallSilent then begin
    { The uninstall log exists when the uninstaller runs with /LOG: from Settings > Apps (UninstallLogging) and from
      the Start menu shortcut, both of which pass it. }
    LogPath := '';
    try
      LogPath := ExpandConstant('{log}');
    except
      LogPath := '';
    end;
    if LogPath <> '' then
      Note := Note + #13#10#13#10 + 'Details: ' + LogPath;
    MsgBox(Note, mbInformation, MB_OK);
  end;
end;

{ Task 4.3: the uninstaller's question, as a "Remove my settings" checkbox, unchecked by default. Closing the window
  keeps the settings too. CreateCustomForm's prototype changed in Inno Setup 6.6.0 (it scales the size itself since). }
function AskRemoveSettings: Boolean;
var
  Form: TSetupForm;
  Msg: TNewStaticText;
  Box: TNewCheckBox;
  OkButton: TNewButton;
  Dir, Why: String;
begin
  Result := False;
  Why := SettingsRemovalRefusal(ExpandConstant('{userappdata}'), Dir);
  if Why <> '' then begin
    Log('CertiFried: not offering to remove the settings: ' + Why);
    Exit;
  end;
  if not DirExists(Dir) then begin
    Log('CertiFried: no settings folder at ' + Dir + '; nothing to ask');
    Exit;
  end;
#if Ver >= EncodeVer(6, 6, 0)
  Form := CreateCustomForm(460, 200, False, True);
#else
  Form := CreateCustomForm;
  Form.ClientWidth := ScaleX(460);
  Form.ClientHeight := ScaleY(200);
#endif
  try
    Form.Caption := 'Uninstall CertiFried Studio';

    Msg := TNewStaticText.Create(Form);
    Msg.Parent := Form;
    Msg.Left := ScaleX(12);
    Msg.Top := ScaleY(12);
    Msg.Width := Form.ClientWidth - ScaleX(24);
    Msg.AutoSize := False;
    Msg.WordWrap := True;
    Msg.Height := ScaleY(110);
    Msg.Caption := 'CertiFried Studio App is being removed. Your settings (scenes, profiles, Studio settings and ' +
      'backups) stay unless you tick the box below. Ticking it deletes this folder:' + #13#10 + Dir + #13#10#13#10 +
      'OBS Studio and CertiFried Studio for your own OBS are not changed either way.';

    Box := TNewCheckBox.Create(Form);
    Box.Parent := Form;
    Box.Left := ScaleX(12);
    Box.Top := Msg.Top + Msg.Height + ScaleY(8);
    Box.Width := Form.ClientWidth - ScaleX(24);
    Box.Height := ScaleY(17);
    Box.Caption := 'Remove my settings';
    Box.Checked := False;

    OkButton := TNewButton.Create(Form);
    OkButton.Parent := Form;
    OkButton.Caption := 'Continue';
    OkButton.Width := Form.CalculateButtonWidth([OkButton.Caption]);
    OkButton.Height := ScaleY(23);
    OkButton.Left := Form.ClientWidth - OkButton.Width - ScaleX(12);
    OkButton.Top := Form.ClientHeight - OkButton.Height - ScaleY(12);
    OkButton.ModalResult := mrOk;
    OkButton.Default := True;

    Form.ActiveControl := OkButton;
#if Ver >= EncodeVer(6, 6, 0)
    Form.FlipAndCenterIfNeeded(True, UninstallProgressForm, False);
#else
    Form.FlipSizeAndCenterIfNeeded(True, UninstallProgressForm, False);
#endif
    Result := (Form.ShowModal = mrOk) and Box.Checked;
  finally
    Form.Free;
  end;
end;

{ Task 2.8: the app's own "Start with Windows" entry and the certifried-studio link registration, each only while it
  starts this installed app (a portable copy's entry, and Electron Studio's own registration, are never touched;
  Electron Studio registers its links again at its next start). }
procedure RemoveOurLoginItemAndLinks;
var
  Exe, Command: String;
begin
  Exe := Lowercase(ExpandConstant('{app}\bin\64bit\certifried-studio.exe'));
  if RegQueryStringValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'CertiFriedStudioApp', Command) and
     (Pos(Exe, Lowercase(Command)) > 0) then begin
    RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'CertiFriedStudioApp');
    Log('Removed the Start with Windows entry CertiFriedStudioApp');
  end;
  if RegQueryStringValue(HKCU, 'Software\Classes\certifried-studio\shell\open\command', '', Command) and
     (Pos(Exe, Lowercase(Command)) > 0) then begin
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\certifried-studio');
    Log('Removed the certifried-studio link registration (it opened this app)');
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then begin
    { Before any file is removed: the wake listener quits (it runs from bin\64bit\wake), and stops starting at sign-in. }
    UpdateGuardWakeUninstall(RemoveBackslash(ExpandConstant('{app}')));
    UnregisterVirtualCamIfOurs;
    RemoveOurLoginItemAndLinks;
    { Task 4.3: a "Remove my settings" checkbox, unchecked by default. A silent uninstall never asks: it keeps the
      settings unless its command line says /REMOVESETTINGS=1. }
    if UninstallSilent then
      RemoveSettingsOnUninstall := RemoveSettingsRequestedOnCmdLine
    else
      RemoveSettingsOnUninstall := AskRemoveSettings;
    Log('CertiFried: remove my settings: ' + YesNo(RemoveSettingsOnUninstall));
  end
  else if CurUninstallStep = usPostUninstall then begin
    if RemoveSettingsOnUninstall then
      RemoveSettingsFolder;
  end;
end;
