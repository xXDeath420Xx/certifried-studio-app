; Focused test Setup for certifried/installer/remove-settings.iss (Task 4.3), run by remove-settings-test.ps1.
;
; A Setup and uninstaller with the same "Remove my settings" code as certifried-studio.iss, working on a made-up
; %APPDATA%: the folder passed as /TESTAPPDATA=<folder> to the uninstaller. It installs nothing but its own uninstaller
; into /DIR=<folder> (it refuses to run without /TESTDIR=<that folder's parent>), writes no registry (no uninstall
; entry), no shortcuts and nothing in the real %APPDATA%, so it can run on any PC, also the owner's.
;   - Setup with /GUARDCHECK=1 logs SettingsRemovalRefusal for a list of made-up %APPDATA% values, one line each
;     ("guard: [<input>] -> [<refusal>] [<dir>]"), then stops (exit code 1) without installing.
;   - The uninstaller removes <TESTAPPDATA>\certifried-studio-app only with /REMOVESETTINGS=1, as the real one does in a
;     silent uninstall, and logs "remove-settings-test: removed=<yes|no>" when asked.
; Build: iscc /O<out dir> certifried\tests\remove-settings-test.iss

[Setup]
AppId=CertiFriedStudioRemoveSettingsTest
AppName=CertiFried Studio remove-settings test
AppVersion=1
DefaultDirName={code:TestDir}\app
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
DirExistsWarning=no
Uninstallable=yes
CreateUninstallRegKey=no
PrivilegesRequired=lowest
OutputBaseFilename=remove-settings-test
CloseApplications=no
SetupLogging=yes

#include "..\installer\remove-settings.iss"

[Code]
function TestDir(Param: String): String;
begin
  Result := RemoveBackslash(ExpandConstant('{param:TESTDIR|}'));
end;

procedure GuardLine(const Input: String);
var
  Dir, Why: String;
begin
  Why := SettingsRemovalRefusal(Input, Dir);
  Log('guard: [' + Input + '] -> [' + Why + '] [' + Dir + ']');
end;

function InitializeSetup: Boolean;
begin
  Result := (TestDir('') <> '') and DirExists(TestDir(''));
  if not Result then begin
    Log('remove-settings-test: refusing to run without an existing /TESTDIR=<folder>');
    Exit;
  end;
  if ExpandConstant('{param:GUARDCHECK|0}') = '1' then begin
    GuardLine('');
    GuardLine('   ');
    GuardLine('C:');
    GuardLine('C:\');
    GuardLine('relative\AppData');
    GuardLine('\AppData');
    GuardLine('\\?\C:\Users\x\AppData\Roaming');
    GuardLine('\\.\C:\Users\x\AppData\Roaming');
    GuardLine('\\server');
    GuardLine('\\server\share');
    GuardLine('\\server\share\');
    GuardLine('C:\Users\..\Roaming');
    GuardLine('C:\Users\.\Roaming');
    GuardLine('C:\Users\\Roaming');
    GuardLine('C:\Users\x:y\Roaming');
    GuardLine('C:\Users\*\Roaming');
    GuardLine('C:/Users/x/AppData/Roaming');
    GuardLine('C:\Users\x\AppData\Roaming');
    GuardLine('C:\Users\x\AppData\Roaming\');
    GuardLine('D:\Profiles\x');
    GuardLine('\\server\share\x\AppData\Roaming');
    Log('remove-settings-test: guard check done');
    Result := False;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Removed: Boolean;
  Note: String;
begin
  if CurUninstallStep = usPostUninstall then begin
    if RemoveSettingsRequestedOnCmdLine then begin
      Removed := RemoveSettingsFolderIn(CmdLineValue('TESTAPPDATA', ''), Note);
      Log('remove-settings-test: removed=' + IntToStr(Ord(Removed)) + ' note=[' + Note + ']');
    end
    else
      Log('remove-settings-test: settings kept (no /REMOVESETTINGS=1)');
  end;
end;
