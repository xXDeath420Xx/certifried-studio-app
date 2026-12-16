; Focused test Setup for certifried/installer/update-guard.iss, run by update-guard-test.ps1.
;
; Installs a tiny package (studio-engine\, veyra-headless\, then bin\held.dll last) into the folder passed as
; /TESTDIR=<folder> (it refuses to run without one), with the same update-guard calls as certifried-studio.iss: the mutex
; from PrepareToInstall, the folders set aside at ssInstall, deleted at ssPostInstall, put back in DeinitializeSetup.
; No uninstaller, no registry, no shortcuts, no settings backup, so it can run on any PC.
; /PAUSEMS=<n> sleeps n ms in PrepareToInstall after taking the mutex, so the test can see it.
; Build: iscc /DPkg=<package folder> /O<out dir> certifried\tests\update-guard-test.iss

#ifndef Pkg
  #error Pkg (the test package folder) is required: iscc /DPkg=<folder> ...
#endif

[Setup]
AppId=CertiFriedStudioUpdateGuardTest
AppName=CertiFried Studio update-guard test
AppVersion=1
DefaultDirName={code:TestDir}
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
DirExistsWarning=no
CreateAppDir=yes
Uninstallable=no
PrivilegesRequired=lowest
OutputBaseFilename=update-guard-test
CloseApplications=no
RestartApplications=no
SetupLogging=yes

[Files]
Source: "{#Pkg}\studio-engine\*"; DestDir: "{app}\studio-engine"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#Pkg}\veyra-headless\*"; DestDir: "{app}\veyra-headless"; Flags: ignoreversion recursesubdirs createallsubdirs
; Last, so a held copy makes Setup stop after both folders were installed (the owner's 2026-12-14 case).
Source: "{#Pkg}\bin\held.dll"; DestDir: "{app}\bin"; Flags: ignoreversion

; update-guard.iss uses app-wait.iss's process list (for the wake listener), as certifried-studio.iss does.
#include "..\installer\app-wait.iss"
#include "..\installer\update-guard.iss"

[Code]
function TestDir(Param: String): String;
begin
  Result := RemoveBackslash(ExpandConstant('{param:TESTDIR|}'));
end;

function InitializeSetup: Boolean;
begin
  Result := (TestDir('') <> '') and DirExists(TestDir(''));
  if not Result then
    Log('update-guard-test: refusing to run without an existing /TESTDIR=<folder>');
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  UpdateGuardHoldMutex;
  Sleep(StrToIntDef(ExpandConstant('{param:PAUSEMS|0}'), 0));
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssInstall then begin
    if not UpdateGuardSetAsideFolders(TestDir('')) then begin
      Log('update-guard-test: set-aside failed, stopping');
      Abort;
    end;
  end
  else if CurStep = ssPostInstall then
    UpdateGuardFinishInstall;
end;

procedure DeinitializeSetup;
begin
  UpdateGuardSetupEnding;
end;
