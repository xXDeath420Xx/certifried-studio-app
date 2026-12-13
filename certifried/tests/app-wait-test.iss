; Focused test Setup for certifried/installer/app-wait.iss (Task 2.15), run by app-wait-test.ps1.
;
; A Setup with the same PrepareToInstall wait as certifried-studio.iss and nothing to install: no files, no uninstaller,
; no registry, no shortcuts, no settings backup. Its "app folder" is the folder passed as /TESTDIR=<folder> (it refuses to
; run without one), so it can run on any PC, also the owner's: it only reads the process list and writes its /LOG.
; Build: iscc /O<out dir> certifried\tests\app-wait-test.iss

[Setup]
AppId=CertiFriedStudioAppWaitTest
AppName=CertiFried Studio app-wait test
AppVersion=1
DefaultDirName={code:TestDir}
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
DirExistsWarning=no
CreateAppDir=yes
Uninstallable=no
PrivilegesRequired=lowest
OutputBaseFilename=app-wait-test
; As in certifried-studio.iss, so the order (our wait first, then the Restart Manager check) is the same.
CloseApplications=yes
RestartApplications=no
SetupLogging=yes

#include "..\installer\app-wait.iss"

[Code]
function TestDir(Param: String): String;
begin
  Result := RemoveBackslash(ExpandConstant('{param:TESTDIR|}'));
end;

function InitializeSetup: Boolean;
begin
  Result := (TestDir('') <> '') and DirExists(TestDir(''));
  if not Result then
    Log('app-wait-test: refusing to run without an existing /TESTDIR=<folder>');
end;

procedure InitializeWizard;
begin
  AppWaitInitializeWizard;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  StillRunning: String;
  MainExeRunning: Boolean;
begin
  Result := '';
  while not AppWaitForExit(TestDir(''), TestDir('') + '\bin\64bit\certifried-studio.exe', StillRunning,
    MainExeRunning) do begin
    if not WizardSilent then
      if MsgBox('Still running: ' + StillRunning + '. Retry?', mbError, MB_RETRYCANCEL) = IDRETRY then
        Continue;
    Log('app-wait-test: stopped; main exe running: ' + IntToStr(Ord(MainExeRunning)));
    Result := 'Still running: ' + StillRunning;
    Exit;
  end;
  Log('app-wait-test: the wait is over');
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssInstall then
    Log('app-wait-test: install step reached');
end;
