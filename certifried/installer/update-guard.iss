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
  3. The wake listener, certifried-wake.exe (wake-to-open Task 6b). It runs from bin\64bit\wake of the app folder (its own
     folder, with its DLLs, so none of them is next to certifried-studio.exe: ruling R17), started at
     sign-in by the HKCU Run value UpdateGuardWakeRunValue while the app's "Open the Studio by voice" switch is on. So
     before any file is replaced (PrepareToInstall: after the mutex above is taken, before the wait for the app folder's
     processes and the settings backup), and on uninstall, UpdateGuardQuitWakeListener asks it to quit (WM_CLOSE to its
     hidden window, class UpdateGuardWakeWindowClass, only when that window's process is this folder's listener), waits
     up to UpdateGuardWakeQuitMs for its mutex to go, and only then ends a certifried-wake.exe that still runs, and only
     one whose image is <app>\bin\64bit\wake\certifried-wake.exe (checked again on the opened process; never any other
     process). After the install, and when Setup ends without finishing after it quit one, UpdateGuardStartWakeListener
     starts it again if the Run value is there and starts this folder's listener: with ExecAsOriginalUser, and never
     elevated (an elevated listener would start the Studio elevated, the app's unelevated switch could not close it,
     and an unelevated update could neither ask nor end it). ExecAsOriginalUser drops only elevation Setup gained
     itself: a Setup started from an elevated program (the app's updater, when the app runs as administrator after the
     performance guard's "Restart elevated") runs with that full token, and so would the listener. So, as the app's
     switch does (wake-switch.cpp runningElevatedByUac), it is then not started; the Run value starts it at the next
     sign-in. A per-user Setup never elevates itself, so its own token is the original user's: TokenElevationTypeFull
     means "do not start". An all-users Setup is elevated either way, so the original user's token is asked instead
     (whoami /groups run with ExecAsOriginalUser): the listener starts only at Medium integrity. UpdateGuardWakeUninstall
     quits it, then removes the Run value when it starts this folder's listener (as the uninstaller does with the app's
     own login item).
  Needs app-wait.iss (process list, image paths) included before this file.
  Kept as a Pascal comment: this file follows app-wait.iss's [Code], where a ";" line is not a comment. }

const
  { The same name as in build rule U01 (certifried/build/rebrand-rules.json). Keep both in sync. }
  UpdateGuardMutexName = 'Local\CertiFriedStudioApp-UpdateInstalling';
  UpdateGuardSuffix = '.cf-previous';
  UpdateGuardRenameTries = 10;
  UpdateGuardRenameWaitMs = 300;
  { The wake listener's names, as in certifried/shared/wake-names.hpp (installer/update-guard-wake.test.mjs keeps them
    the same). }
  UpdateGuardWakeRunKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
  UpdateGuardWakeRunValue = 'CertiFried Studio wake';
  UpdateGuardWakeWindowClass = 'CertiFriedWake';
  UpdateGuardWakeMutexName = 'Local\CertiFriedStudio-Wake';
  { The listener's path in the app folder: '\' + wake-names.hpp kListenerInApp (its own folder, ruling R17). }
  UpdateGuardWakeExeInApp = '\bin\64bit\wake\certifried-wake.exe';
  { How long a listener asked to quit gets for its mutex to go; then how long each one still running gets to exit by
    itself before it is ended; then how long Setup waits for the ended one to be gone. }
  UpdateGuardWakeQuitMs = 5000;
  UpdateGuardWakeGraceMs = 2000;
  UpdateGuardWakeEndWaitMs = 3000;
  UpdateGuardWakePollMs = 100;
  UpdateGuardWmClose = $0010;
  UpdateGuardSynchronize = $00100000;
  UpdateGuardProcessTerminate = $0001;
  UpdateGuardWaitObject0 = 0;
  UpdateGuardTokenQuery = $0008;
  { TOKEN_INFORMATION_CLASS TokenElevationType, and its values. }
  UpdateGuardTokenElevationTypeClass = 18;
  UpdateGuardElevationDefault = 1;
  UpdateGuardElevationFull = 2;
  UpdateGuardElevationLimited = 3;
  { The Medium mandatory level's SID, in whoami /groups for an unelevated token. }
  UpdateGuardMediumLabelSid = 'S-1-16-8192';

var
  UpdateGuardMutex: THandle;
  UpdateGuardAppDir: String;
  { The folders this run renamed to <name>.cf-previous and has not yet deleted or put back. }
  UpdateGuardSetAside: TArrayOfString;
  UpdateGuardInstallStarted: Boolean;
  UpdateGuardInstallFinished: Boolean;
  { This run made a wake listener of UpdateGuardWakeAppDir quit (or ended it); UpdateGuardStartWakeListener has run
    (it starts the listener only when its switch is on). }
  UpdateGuardWakeQuit: Boolean;
  UpdateGuardWakeStarted: Boolean;
  UpdateGuardWakeAppDir: String;

function UpdateGuardCreateMutex(Attributes: THandle; InitialOwner: Integer; Name: String): THandle;
  external 'CreateMutexW@kernel32.dll stdcall';
function UpdateGuardCloseHandle(Handle: THandle): Integer;
  external 'CloseHandle@kernel32.dll stdcall';
function UpdateGuardOpenMutex(DesiredAccess: Cardinal; InheritHandle: Integer; Name: String): THandle;
  external 'OpenMutexW@kernel32.dll stdcall';
function UpdateGuardGetWindowThreadProcessId(Wnd: HWND; var ProcessId: Cardinal): Cardinal;
  external 'GetWindowThreadProcessId@user32.dll stdcall';
function UpdateGuardTerminateProcess(Process: THandle; ExitCode: Cardinal): Integer;
  external 'TerminateProcess@kernel32.dll stdcall';
function UpdateGuardWaitForSingleObject(Handle: THandle; Milliseconds: Cardinal): Cardinal;
  external 'WaitForSingleObject@kernel32.dll stdcall';
function UpdateGuardGetCurrentProcess: THandle;
  external 'GetCurrentProcess@kernel32.dll stdcall';
function UpdateGuardOpenProcessToken(Process: THandle; DesiredAccess: Cardinal; var Token: THandle): Integer;
  external 'OpenProcessToken@advapi32.dll stdcall';
function UpdateGuardGetTokenInformation(Token: THandle; InfoClass: Integer; var Info: Cardinal; InfoLength: Cardinal;
  var ReturnLength: Cardinal): Integer;
  external 'GetTokenInformation@advapi32.dll stdcall';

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

{ ---------------------------------------------------------------- the wake listener }

function UpdateGuardWakeExe(const AppDir: String): String;
begin
  Result := RemoveBackslash(AppDir) + UpdateGuardWakeExeInApp;
end;

{ True while a wake listener runs in this Windows session (it holds UpdateGuardWakeMutexName). }
function UpdateGuardWakeMutexExists: Boolean;
var
  H: THandle;
begin
  H := UpdateGuardOpenMutex(UpdateGuardSynchronize, 0, UpdateGuardWakeMutexName);
  Result := H <> 0;
  if Result then
    UpdateGuardCloseHandle(H);
end;

{ The ids of the processes whose image is AppDir's certifried-wake.exe (any session). False when the process list
  cannot be read. }
function UpdateGuardWakePids(const AppDir: String; var Pids: TAppWaitPids): Boolean;
var
  Prefixes: TArrayOfString;
  List: TAppWaitProcesses;
  Exe: String;
  I, N: Integer;
begin
  SetArrayLength(Pids, 0);
  Exe := UpdateGuardWakeExe(AppDir);
  AppWaitPrefixes(RemoveBackslash(AppDir), Prefixes);
  Result := AppWaitList(Prefixes, AppWaitGetCurrentProcessId, '', List);
  if not Result then
    Exit;
  for I := 0 to GetArrayLength(List) - 1 do
    if AppWaitSameFile(List[I].Path, Exe) then begin
      N := GetArrayLength(Pids);
      SetArrayLength(Pids, N + 1);
      Pids[N] := List[I].Pid;
    end;
end;

{ Ends process Pid, only when its image, read again from the opened process (so a reused id is never hit), is Exe.
  It first gets UpdateGuardWakeGraceMs to exit by itself (a listener that was asked to quit may be exiting). True when
  it is gone. }
function UpdateGuardEndWake(const Pid: Cardinal; const Exe: String): Boolean;
var
  H: THandle;
  Buf, Path: String;
  Size: Cardinal;
begin
  Result := False;
  H := AppWaitOpenProcess(UpdateGuardProcessTerminate or AppWaitProcessQueryLimitedInformation or
    UpdateGuardSynchronize, 0, Pid);
  if H = 0 then begin
    Log('CertiFried: could not open the wake listener (pid ' + IntToStr(Pid) + '): ' + SysErrorMessage(DLLGetLastError));
    Exit;
  end;
  try
    Buf := StringOfChar(' ', AppWaitPathChars);
    Size := Length(Buf);
    Path := '';
    if (AppWaitQueryFullProcessImageName(H, 0, Buf, Size) <> 0) and (Size < Length(Buf)) then
      Path := AppWaitPlainPath(Copy(Buf, 1, Size));
    if (Path = '') or not AppWaitSameFile(Path, Exe) then begin
      Log('CertiFried: not ending pid ' + IntToStr(Pid) + ': it is not ' + Exe + ' (' + Path + ')');
      Exit;
    end;
    if UpdateGuardWaitForSingleObject(H, UpdateGuardWakeGraceMs) = UpdateGuardWaitObject0 then begin
      Log('CertiFried: the wake listener (pid ' + IntToStr(Pid) + ') exited by itself');
      Result := True;
      Exit;
    end;
    if UpdateGuardTerminateProcess(H, 1) = 0 then begin
      Log('CertiFried: could not end the wake listener (pid ' + IntToStr(Pid) + '): ' + SysErrorMessage(DLLGetLastError));
      Exit;
    end;
    Result := UpdateGuardWaitForSingleObject(H, UpdateGuardWakeEndWaitMs) = UpdateGuardWaitObject0;
    if Result then
      Log('CertiFried: ended the wake listener (pid ' + IntToStr(Pid) + '): it had not quit when asked')
    else
      Log('CertiFried: the wake listener (pid ' + IntToStr(Pid) + ') was ended but has not exited yet');
  finally
    UpdateGuardCloseHandle(H);
  end;
end;

{ Makes the wake listener of AppDir quit, so none of its files is in use (see 3. above). A listener started from
  another folder (another install) is left alone. Never fails Setup: what still runs is waited for, and named, by the
  wait for the app folder's processes that follows (app-wait.iss). }
procedure UpdateGuardQuitWakeListener(const AppDir: String);
var
  Exe, Buf, Path: String;
  Wnd: HWND;
  WndPid: Cardinal;
  Pids: TAppWaitPids;
  Asked: Boolean;
  Start: Int64;
  I: Integer;
begin
  if not AppWaitDirIsSafe(AppDir) then begin
    Log('CertiFried: not looking for the wake listener: unexpected app folder ' + AppDir);
    Exit;
  end;
  Exe := UpdateGuardWakeExe(AppDir);
  Asked := False;
  { 1. A polite quit: WM_CLOSE to its hidden top-level window, when that window is this folder's listener's. }
  Wnd := FindWindowByClassName(UpdateGuardWakeWindowClass);
  if Wnd <> 0 then begin
    WndPid := 0;
    UpdateGuardGetWindowThreadProcessId(Wnd, WndPid);
    Buf := StringOfChar(' ', AppWaitPathChars);
    Path := AppWaitPlainPath(AppWaitImagePath(WndPid, Buf));
    if (WndPid <> 0) and (Path <> '') and AppWaitSameFile(Path, Exe) then begin
      Asked := PostMessage(Wnd, UpdateGuardWmClose, 0, 0);
      if Asked then
        Log('CertiFried: asked the wake listener to quit (pid ' + IntToStr(WndPid) + ')')
      else
        Log('CertiFried: could not ask the wake listener to quit (pid ' + IntToStr(WndPid) + ')');
    end
    else
      Log('CertiFried: a wake listener of another folder runs (' + Path + ', pid ' + IntToStr(WndPid) + '); left alone');
  end;
  { 2. Up to UpdateGuardWakeQuitMs for its mutex to go. }
  if Asked then begin
    UpdateGuardWakeQuit := True;
    UpdateGuardWakeAppDir := RemoveBackslash(AppDir);
    Start := AppWaitGetTickCount64;
    while UpdateGuardWakeMutexExists and (AppWaitGetTickCount64 - Start < UpdateGuardWakeQuitMs) do
      Sleep(UpdateGuardWakePollMs);
    if UpdateGuardWakeMutexExists then
      Log('CertiFried: the wake listener did not quit within ' + IntToStr(UpdateGuardWakeQuitMs div 1000) + ' s')
    else
      Log('CertiFried: the wake listener quit (after ' + AppWaitSeconds(AppWaitGetTickCount64 - Start) + ' s)');
  end;
  { 3. Only then, and only this folder's certifried-wake.exe: end what still runs (also one in another session). }
  if not UpdateGuardWakePids(AppDir, Pids) then begin
    Log('CertiFried: could not list the running processes to look for the wake listener');
    Exit;
  end;
  if (GetArrayLength(Pids) = 0) and not Asked then begin
    Log('CertiFried: no wake listener runs from ' + AppDir);
    Exit;
  end;
  if GetArrayLength(Pids) > 0 then begin
    UpdateGuardWakeQuit := True;
    UpdateGuardWakeAppDir := RemoveBackslash(AppDir);
  end;
  for I := 0 to GetArrayLength(Pids) - 1 do
    UpdateGuardEndWake(Pids[I], Exe);
end;

{ True when the Run value is there and starts AppDir's listener (the app's switch writes its quoted path); Data is the
  value's text ('' when there is none). }
function UpdateGuardWakeRunValueIsOurs(const AppDir: String; var Data: String): Boolean;
begin
  Data := '';
  Result := RegQueryStringValue(HKCU, UpdateGuardWakeRunKey, UpdateGuardWakeRunValue, Data) and
    (Pos(Lowercase(UpdateGuardWakeExe(AppDir)), Lowercase(Data)) > 0);
end;

{ This Setup's own TokenElevationType (UpdateGuardElevation*), or 0 when it cannot be read. }
function UpdateGuardElevationType: Cardinal;
var
  Token: THandle;
  Size: Cardinal;
begin
  Result := 0;
  if UpdateGuardOpenProcessToken(UpdateGuardGetCurrentProcess, UpdateGuardTokenQuery, Token) = 0 then
    Exit;
  try
    if UpdateGuardGetTokenInformation(Token, UpdateGuardTokenElevationTypeClass, Result, 4, Size) = 0 then
      Result := 0;
  finally
    UpdateGuardCloseHandle(Token);
  end;
end;

function UpdateGuardElevationName(const T: Cardinal): String;
begin
  case T of
    UpdateGuardElevationDefault: Result := 'Default';
    UpdateGuardElevationFull: Result := 'Full';
    UpdateGuardElevationLimited: Result := 'Limited';
  else
    Result := 'unknown';
  end;
end;

{ '' when a listener started with ExecAsOriginalUser would not be elevated, else why it would be (or may be). }
function UpdateGuardWakeElevatedWhy: String;
var
  T: Cardinal;
  ResultCode: Integer;
begin
  Result := '';
  if not IsAdminInstallMode then begin
    { A per-user Setup never elevates itself: its token is the original user's. }
    T := UpdateGuardElevationType;
    Log('CertiFried: Setup''s elevation type: ' + UpdateGuardElevationName(T) + ' (per-user install)');
    if T = UpdateGuardElevationFull then
      Result := 'this Setup runs as administrator (it was started from an elevated program), and so would the listener'
    else if T = 0 then
      Result := 'this Setup''s elevation could not be read';
    Exit;
  end;
  { An all-users Setup is elevated either way: ask the original user's token for its integrity level. }
  if not ExecAsOriginalUser(ExpandConstant('{cmd}'), '/C whoami /groups | findstr /C:"' + UpdateGuardMediumLabelSid +
     '" >nul', '', SW_HIDE, ewWaitUntilTerminated, ResultCode) then
    Result := 'the original user''s elevation could not be checked (' + SysErrorMessage(ResultCode) + ')'
  else if ResultCode <> 0 then
    Result := 'the user this Setup was started by runs as administrator (not at Medium integrity), and so would the listener'
  else
    Log('CertiFried: the user this all-users Setup was started by runs at Medium integrity (not elevated)');
end;

{ Starts AppDir's wake listener when its switch is on (the Run value starts it), as the original user and without
  waiting, and never elevated (see 3. above). Never fails Setup. }
procedure UpdateGuardStartWakeListener(const AppDir, Reason: String);
var
  Exe, Data, Why: String;
  ResultCode: Integer;
begin
  UpdateGuardWakeStarted := True;
  Exe := UpdateGuardWakeExe(AppDir);
  if not UpdateGuardWakeRunValueIsOurs(AppDir, Data) then begin
    if Data = '' then
      Log('CertiFried: the wake listener is off (no Run value "' + UpdateGuardWakeRunValue + '"); not starting it')
    else
      Log('CertiFried: the Run value "' + UpdateGuardWakeRunValue + '" starts another listener (' + Data +
        '); not starting ' + Exe);
    Exit;
  end;
  if not FileExists(Exe) then begin
    Log('CertiFried: not starting the wake listener: ' + Exe + ' not found');
    Exit;
  end;
  if UpdateGuardWakeMutexExists then begin
    Log('CertiFried: a wake listener already runs in this session; not starting another');
    Exit;
  end;
  Why := UpdateGuardWakeElevatedWhy;
  if Why <> '' then begin
    Log('CertiFried: not starting the wake listener: ' + Why + '; it starts at the next sign-in');
    Exit;
  end;
  if ExecAsOriginalUser(Exe, '', ExtractFileDir(Exe), SW_HIDE, ewNoWait, ResultCode) then
    Log('CertiFried: started the wake listener ' + Exe + ' (' + Reason + ')')
  else
    Log('CertiFried: could not start the wake listener ' + Exe + ': ' + SysErrorMessage(ResultCode));
end;

{ Uninstall (usUninstall, before files are removed): quit AppDir's listener, then remove the Run value when it starts
  AppDir's listener; a value that starts another install's listener stays. }
procedure UpdateGuardWakeUninstall(const AppDir: String);
var
  Data: String;
begin
  UpdateGuardQuitWakeListener(AppDir);
  if UpdateGuardWakeRunValueIsOurs(AppDir, Data) then begin
    if RegDeleteValue(HKCU, UpdateGuardWakeRunKey, UpdateGuardWakeRunValue) then
      Log('CertiFried: removed the Run value "' + UpdateGuardWakeRunValue + '" (the wake listener no longer starts at sign-in)')
    else
      Log('CertiFried: could not remove the Run value "' + UpdateGuardWakeRunValue + '"');
  end
  else if Data <> '' then
    Log('CertiFried: kept the Run value "' + UpdateGuardWakeRunValue + '": it starts another listener (' + Data + ')');
end;

{ DeinitializeSetup: Setup is ending. Puts the set-aside folders back when the install did not finish (Inno has rolled
  back the files it had copied by now), releases the mutex, and starts the wake listener again if this run quit it and
  the install did not start it. }
procedure UpdateGuardSetupEnding;
begin
  if (GetArrayLength(UpdateGuardSetAside) > 0) and not UpdateGuardInstallFinished then begin
    Log('CertiFried: Setup is ending without finishing the install; putting the replaced folders back');
    UpdateGuardPutBack;
  end;
  UpdateGuardReleaseMutex;
  if UpdateGuardWakeQuit and not UpdateGuardWakeStarted then
    UpdateGuardStartWakeListener(UpdateGuardWakeAppDir, 'Setup ended without finishing the install');
end;
