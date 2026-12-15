[Code]
{ CertiFried Studio: keeps an update safe when the app is opened during it, or when it stops part-way.

  Included by certifried-studio.iss and by the focused test certifried/tests/update-guard-test.iss.

  Why (2026-12-14, cf.140 -> cf.142 on the owner's PC): the app was opened again while the updater's Setup was copying
  files. Its certifried-bridge.dll was then in use, Setup stopped and rolled back, and the app was left without its Veyra
  helper: [InstallDelete] had already deleted veyra-headless, and Inno never undoes an [InstallDelete].

  1. The "update installing" mutex, UpdateGuardMutexName. Setup holds it from PrepareToInstall (before the wait for the
     app to exit, the settings backup and any file) until it starts the app again or ends. The app looks for it first
     thing in main() (build rule U01, certifried/PATCHES.md) and quits at once while it exists, so an app opened during
     an update never holds the files Setup replaces. Inno retries a file that is in use 4 times before it gives up, so
     the moment that quitting app exists does no harm. RelaunchApp releases the mutex before it starts the app.
  2. Folders replaced as a whole (UpdateGuardNames: studio-engine, veyra-headless; files of an older build must never
     stay behind in them). At the install step they are renamed to <name>.cf-previous before any file is copied; the
     renamed copy is deleted only once the install has finished, and put back when Setup ends without finishing. A
     <name>.cf-previous that a killed Setup left behind is put back (when <name> is missing) or deleted at the next run.
  Kept as a Pascal comment: this file follows app-wait.iss's [Code], where a ";" line is not a comment. }

const
  { The same name as in build rule U01 (certifried/build/rebrand-rules.json). Keep both in sync. }
  UpdateGuardMutexName = 'Local\CertiFriedStudioApp-UpdateInstalling';
  UpdateGuardSuffix = '.cf-previous';
  UpdateGuardRenameTries = 10;
  UpdateGuardRenameWaitMs = 300;

var
  UpdateGuardMutex: THandle;
  UpdateGuardAppDir: String;
  { The folders this run renamed to <name>.cf-previous and has not yet deleted or put back. }
  UpdateGuardSetAside: TArrayOfString;
  UpdateGuardInstallStarted: Boolean;
  UpdateGuardInstallFinished: Boolean;

function UpdateGuardCreateMutex(Attributes: THandle; InitialOwner: Integer; Name: String): THandle;
  external 'CreateMutexW@kernel32.dll stdcall';
function UpdateGuardCloseHandle(Handle: THandle): Integer;
  external 'CloseHandle@kernel32.dll stdcall';

procedure UpdateGuardNames(var Names: TArrayOfString);
begin
  SetArrayLength(Names, 2);
  Names[0] := 'studio-engine';
  Names[1] := 'veyra-headless';
end;

{ ---------------------------------------------------------------- the mutex }

procedure UpdateGuardHoldMutex;
begin
  if UpdateGuardMutex <> 0 then
    Exit;
  UpdateGuardMutex := UpdateGuardCreateMutex(0, 0, UpdateGuardMutexName);
  if UpdateGuardMutex = 0 then
    Log('CertiFried: could not create ' + UpdateGuardMutexName + ' (' + SysErrorMessage(DLLGetLastError) +
      '); the app is not kept from starting during this update')
  else
    Log('CertiFried: holding ' + UpdateGuardMutexName + ': the app does not start until Setup releases it');
end;

procedure UpdateGuardReleaseMutex;
begin
  if UpdateGuardMutex = 0 then
    Exit;
  UpdateGuardCloseHandle(UpdateGuardMutex);
  UpdateGuardMutex := 0;
  Log('CertiFried: released ' + UpdateGuardMutexName);
end;

{ ---------------------------------------------------------------- the replaced folders }

{ Renames a folder, retrying for about 3 s (a virus scanner may still have a file open for a moment). }
function UpdateGuardRename(const OldName, NewName: String): Boolean;
var
  Attempt: Integer;
begin
  Result := False;
  for Attempt := 1 to UpdateGuardRenameTries do begin
    if RenameFile(OldName, NewName) then begin
      Result := True;
      Exit;
    end;
    if Attempt < UpdateGuardRenameTries then
      Sleep(UpdateGuardRenameWaitMs);
  end;
  Log('CertiFried: could not rename ' + OldName + ' to ' + NewName + ': ' + SysErrorMessage(DLLGetLastError));
end;

{ Deletes a folder of the app (only <app>\<name> or <app>\<name>.cf-previous of UpdateGuardNames). DelTree first; what
  it leaves (paths over 260 characters in studio-engine's node_modules) is removed with cmd's rd and the \\?\ prefix. }
function UpdateGuardDeleteTree(const Dir: String): Boolean;
var
  Names: TArrayOfString;
  I, ResultCode: Integer;
  Allowed: Boolean;
begin
  Allowed := False;
  UpdateGuardNames(Names);
  for I := 0 to GetArrayLength(Names) - 1 do
    if (CompareText(Dir, UpdateGuardAppDir + '\' + Names[I]) = 0) or
       (CompareText(Dir, UpdateGuardAppDir + '\' + Names[I] + UpdateGuardSuffix) = 0) then
      Allowed := True;
  if (Length(UpdateGuardAppDir) < 4) or not Allowed then begin
    Log('CertiFried: not deleting ' + Dir + ': not a replaced folder of the app');
    Result := False;
    Exit;
  end;
  if not DirExists(Dir) then begin
    Result := True;
    Exit;
  end;
  DelTree(Dir, True, True, True);
  if DirExists(Dir) then
    Exec(ExpandConstant('{cmd}'), '/C rd /S /Q "\\?\' + Dir + '"', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Result := not DirExists(Dir);
  if not Result then
    Log('CertiFried: could not fully delete ' + Dir);
end;

{ Puts back every folder this run set aside: the partly installed new folder, if any, is deleted first. What cannot be
  put back stays at <name>.cf-previous, and the next Setup puts it back. }
procedure UpdateGuardPutBack;
var
  I: Integer;
  Dir, Prev: String;
begin
  for I := GetArrayLength(UpdateGuardSetAside) - 1 downto 0 do begin
    Dir := UpdateGuardAppDir + '\' + UpdateGuardSetAside[I];
    Prev := Dir + UpdateGuardSuffix;
    if not UpdateGuardDeleteTree(Dir) then
      Log('CertiFried: ' + Dir + ' was left as it is; the copy from before this update stays at ' + Prev)
    else if UpdateGuardRename(Prev, Dir) then
      Log('CertiFried: put back ' + Dir + ' as it was before this update')
    else
      Log('CertiFried: the copy of ' + Dir + ' from before this update stays at ' + Prev);
  end;
  SetArrayLength(UpdateGuardSetAside, 0);
end;

{ The install step (CurStepChanged ssInstall), before any file is copied. True when every replaced folder that exists
  was renamed to <name>.cf-previous. False when one could not be: what was renamed is put back and Setup must stop
  (nothing changed). }
function UpdateGuardSetAsideFolders(const AppDir: String): Boolean;
var
  Names: TArrayOfString;
  I, N: Integer;
  Dir, Prev: String;
begin
  Result := True;
  UpdateGuardAppDir := RemoveBackslash(AppDir);
  UpdateGuardInstallStarted := True;
  SetArrayLength(UpdateGuardSetAside, 0);
  UpdateGuardNames(Names);
  for I := 0 to GetArrayLength(Names) - 1 do begin
    Dir := UpdateGuardAppDir + '\' + Names[I];
    Prev := Dir + UpdateGuardSuffix;
    if DirExists(Prev) then begin
      if not DirExists(Dir) then begin
        Log('CertiFried: ' + Prev + ' was left by a Setup that did not finish; putting it back first');
        UpdateGuardRename(Prev, Dir);
      end
      else begin
        Log('CertiFried: deleting ' + Prev + ', left by an earlier Setup');
        UpdateGuardDeleteTree(Prev);
      end;
    end;
    if not DirExists(Dir) then
      Continue;
    if DirExists(Prev) or not UpdateGuardRename(Dir, Prev) then begin
      Log('CertiFried: update stopped: ' + Dir + ' could not be set aside; nothing was changed');
      Result := False;
      Break;
    end;
    N := GetArrayLength(UpdateGuardSetAside);
    SetArrayLength(UpdateGuardSetAside, N + 1);
    UpdateGuardSetAside[N] := Names[I];
    Log('CertiFried: set aside ' + Dir + ' as ' + Prev + ' until the install has finished');
  end;
  if not Result then
    UpdateGuardPutBack;
end;

{ CurStepChanged ssPostInstall: every file is installed, so the set-aside folders are no longer needed. }
procedure UpdateGuardFinishInstall;
var
  I: Integer;
  Prev: String;
begin
  UpdateGuardInstallFinished := True;
  for I := 0 to GetArrayLength(UpdateGuardSetAside) - 1 do begin
    Prev := UpdateGuardAppDir + '\' + UpdateGuardSetAside[I] + UpdateGuardSuffix;
    if UpdateGuardDeleteTree(Prev) then
      Log('CertiFried: deleted ' + Prev + ' (the install has finished)')
    else
      Log('CertiFried: ' + Prev + ' is deleted by the next Setup');
  end;
  SetArrayLength(UpdateGuardSetAside, 0);
end;

{ DeinitializeSetup: Setup is ending. Puts the set-aside folders back when the install did not finish (Inno has rolled
  back the files it had copied by now), and releases the mutex. }
procedure UpdateGuardSetupEnding;
begin
  if (GetArrayLength(UpdateGuardSetAside) > 0) and not UpdateGuardInstallFinished then begin
    Log('CertiFried: Setup is ending without finishing the install; putting the replaced folders back');
    UpdateGuardPutBack;
  end;
  UpdateGuardReleaseMutex;
end;
