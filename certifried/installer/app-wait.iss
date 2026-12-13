; CertiFried Studio: Setup waits for the app it updates to exit (Task 2.15, ruling R33).
;
; Included by certifried-studio.iss, which calls AppWaitForExit from PrepareToInstall: before the settings backup and
; before any file is copied or replaced. Also included by the focused test certifried/tests/app-wait-test.iss.
;
; Why: the certifried-bridge updater starts Setup at OBS_FRONTEND_EVENT_EXIT, while the app is still shutting down. With
; Studio's engine and the browser docks loaded, the app and its helpers run for several more seconds, and the browser
; docks' cookie files they hold made the settings backup fail (Task 2.14 report).
;
; What it does: lists the running processes (K32EnumProcesses) whose executable (QueryFullProcessImageNameW, which also
; reads an elevated process's path) is inside the app folder ({app}; case-insensitive, whole-folder match, so
; "...\CertiFried Studio App2\" is not inside "...\CertiFried Studio App\"; the folder's 8.3 short form and 8.3 names in
; a process's path count too), and polls every AppWaitPollMs until none is left or AppWaitTimeoutMs has passed. It
; never ends a process. (WMI's Win32_Process was not used: one query took about 5 s on a PC with 750 processes.) It needs nothing from the Setup that started it, so it works whichever old version runs the
; updater. Every step goes to the Setup log (the updater's updates\last-install.log).

[Code]
const
  AppWaitTimeoutMs = 60000;
  AppWaitPollMs = 500;
  { Each still-running process is logged at most once in this time. }
  AppWaitRepeatLogMs = 5000;
  { The wizard's marquee is animated in steps of this length while waiting. }
  AppWaitSliceMs = 50;
  { At most this many processes are named in the message and the final log line. }
  AppWaitMaxNamed = 8;
  AppWaitProcessQueryLimitedInformation = $1000;
  AppWaitErrorInsufficientBuffer = 122;
  { Process ids are read into a String of this many characters (2 per id), doubled while too small, up to the maximum. }
  AppWaitPidBufferChars = 8192;
  AppWaitPidBufferMaxChars = 131072;
  AppWaitPathChars = 1024;

type
  TAppWaitProcess = record
    Pid: Cardinal;
    Name: String;
    Path: String;
  end;
  TAppWaitProcesses = array of TAppWaitProcess;
  TAppWaitPids = array of Cardinal;
  TAppWaitTicks = array of Int64;

var
  { Shown while waiting in an interactive Setup (created by AppWaitInitializeWizard). }
  AppWaitPage: TOutputMarqueeProgressWizardPage;

function AppWaitGetCurrentProcessId: Cardinal;
  external 'GetCurrentProcessId@kernel32.dll stdcall';
function AppWaitGetTickCount64: Int64;
  external 'GetTickCount64@kernel32.dll stdcall';
function AppWaitOpenProcess(DesiredAccess: Cardinal; InheritHandle: Integer; ProcessId: Cardinal): THandle;
  external 'OpenProcess@kernel32.dll stdcall';
function AppWaitCloseHandle(Handle: THandle): Integer;
  external 'CloseHandle@kernel32.dll stdcall';
function AppWaitQueryFullProcessImageName(Process: THandle; Flags: Cardinal; ExeName: String; var Size: Cardinal): Integer;
  external 'QueryFullProcessImageNameW@kernel32.dll stdcall';
function AppWaitEnumProcesses(Pids: String; Bytes: Cardinal; var BytesReturned: Cardinal): Integer;
  external 'K32EnumProcesses@kernel32.dll stdcall';
function AppWaitGetLongPathName(ShortPath: String; LongPath: String; Size: Cardinal): Cardinal;
  external 'GetLongPathNameW@kernel32.dll stdcall';
function AppWaitGetShortPathName(LongPath: String; ShortPath: String; Size: Cardinal): Cardinal;
  external 'GetShortPathNameW@kernel32.dll stdcall';

procedure AppWaitInitializeWizard;
begin
  AppWaitPage := CreateOutputMarqueeProgressPage('Waiting for CertiFried Studio to close',
    'Setup continues as soon as CertiFried Studio has closed. It does not close it for you.');
end;

{ P without a \\?\ or \\?\UNC\ prefix. }
function AppWaitPlainPath(const P: String): String;
begin
  Result := P;
  if Copy(Result, 1, 8) = '\\?\UNC\' then
    Result := '\\' + Copy(Result, 9, Length(Result))
  else if Copy(Result, 1, 4) = '\\?\' then
    Result := Copy(Result, 5, Length(Result));
end;

{ GetLongPathNameW/GetShortPathNameW of P (Long chooses which), or '' when it fails (for example when P is gone). }
function AppWaitConvertPath(const P: String; const Long: Boolean): String;
var
  Buf: String;
  N: Cardinal;
begin
  Result := '';
  Buf := StringOfChar(' ', 1024);
  if Long then
    N := AppWaitGetLongPathName(P, Buf, 1024)
  else
    N := AppWaitGetShortPathName(P, Buf, 1024);
  if N >= 1024 then begin
    { Too small: N is the size needed, with the terminating null. }
    if N > 32768 then
      Exit;
    Buf := StringOfChar(' ', N);
    if Long then
      N := AppWaitGetLongPathName(P, Buf, Length(Buf))
    else
      N := AppWaitGetShortPathName(P, Buf, Length(Buf));
  end;
  if (N > 0) and (N < Length(Buf)) then
    Result := Copy(Buf, 1, N);
end;

{ The executable of process Pid (QueryFullProcessImageNameW with PROCESS_QUERY_LIMITED_INFORMATION, which is also
  granted for an elevated process of the same user), or '' when it cannot be read (other users' and protected
  processes, or a process that has just ended). Buf is a scratch buffer of AppWaitPathChars characters, reused. }
function AppWaitImagePath(const Pid: Cardinal; var Buf: String): String;
var
  H: THandle;
  Big: String;
  Size: Cardinal;
begin
  Result := '';
  H := AppWaitOpenProcess(AppWaitProcessQueryLimitedInformation, 0, Pid);
  if H = 0 then
    Exit;
  try
    Size := Length(Buf);
    if AppWaitQueryFullProcessImageName(H, 0, Buf, Size) <> 0 then begin
      if Size < Length(Buf) then
        Result := Copy(Buf, 1, Size);
    end
    else if DLLGetLastError = AppWaitErrorInsufficientBuffer then begin
      Big := StringOfChar(' ', 32768);
      Size := Length(Big);
      if (AppWaitQueryFullProcessImageName(H, 0, Big, Size) <> 0) and (Size < Length(Big)) then
        Result := Copy(Big, 1, Size);
    end;
  finally
    AppWaitCloseHandle(H);
  end;
end;

{ The ids of all running processes into Pids. False when they cannot be read. K32EnumProcesses writes 32-bit ids into
  the String's characters, two characters per id. }
function AppWaitAllPids(var Pids: TAppWaitPids): Boolean;
var
  Buf: String;
  Bytes, Returned: Cardinal;
  I, Count: Integer;
begin
  Result := False;
  Bytes := AppWaitPidBufferChars * 2;
  repeat
    Buf := StringOfChar(' ', Bytes div 2);
    Returned := 0;
    if AppWaitEnumProcesses(Buf, Bytes, Returned) = 0 then
      Exit;
    { A full buffer may mean more ids did not fit. }
    if (Returned < Bytes) or (Bytes >= AppWaitPidBufferMaxChars * 2) then
      Break;
    Bytes := Bytes * 2;
  until False;
  Count := Returned div 4;
  SetArrayLength(Pids, Count);
  for I := 0 to Count - 1 do
    Pids[I] := Cardinal(Ord(Buf[2 * I + 1])) or (Cardinal(Ord(Buf[2 * I + 2])) shl 16);
  Result := True;
end;

{ True for an absolute folder below a drive root (X:\name...) or below a share (\\server\share\name...). A drive or
  share root is refused: every process would be "inside" it. }
function AppWaitDirIsSafe(const Dir: String): Boolean;
var
  D, Rest: String;
  P: Integer;
begin
  D := RemoveBackslash(AppWaitPlainPath(Dir));
  Result := False;
  if (Length(D) >= 4) and (D[2] = ':') and (D[3] = '\') then
    Result := (Pos('\\', D) = 0)
  else if Copy(D, 1, 2) = '\\' then begin
    { \\server\share\name: two more backslashes after the leading pair, each followed by a name. }
    Rest := Copy(D, 3, Length(D));
    P := Pos('\', Rest);
    if P > 1 then begin
      Rest := Copy(Rest, P + 1, Length(Rest));
      P := Pos('\', Rest);
      Result := (P > 1) and (P < Length(Rest)) and (Pos('\\', Rest) = 0);
    end;
  end;
end;

procedure AppWaitAddPrefix(var Prefixes: TArrayOfString; const Dir: String);
var
  P: String;
  I: Integer;
begin
  if Dir = '' then
    Exit;
  P := AnsiUppercase(AddBackslash(AppWaitPlainPath(Dir)));
  for I := 0 to GetArrayLength(Prefixes) - 1 do
    if Prefixes[I] = P then
      Exit;
  I := GetArrayLength(Prefixes);
  SetArrayLength(Prefixes, I + 1);
  Prefixes[I] := P;
end;

{ The app folder as given, in its long form and in its 8.3 short form, upper-case, each ending with a backslash. }
procedure AppWaitPrefixes(const AppDir: String; var Prefixes: TArrayOfString);
begin
  SetArrayLength(Prefixes, 0);
  AppWaitAddPrefix(Prefixes, RemoveBackslash(AppDir));
  AppWaitAddPrefix(Prefixes, AppWaitConvertPath(RemoveBackslash(AppDir), True));
  AppWaitAddPrefix(Prefixes, AppWaitConvertPath(RemoveBackslash(AppDir), False));
end;

function AppWaitStartsWithAny(const UpperPath: String; const Prefixes: TArrayOfString): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 0 to GetArrayLength(Prefixes) - 1 do
    if Copy(UpperPath, 1, Length(Prefixes[I])) = Prefixes[I] then begin
      Result := True;
      Exit;
    end;
end;

{ True when Path is inside one of Prefixes. A path with an 8.3 name in it (a "~") is also compared in its long form. }
function AppWaitIsInside(const Path: String; const Prefixes: TArrayOfString): Boolean;
var
  P, L: String;
begin
  P := AppWaitPlainPath(Path);
  Result := AppWaitStartsWithAny(AnsiUppercase(P), Prefixes);
  if not Result and (Pos('~', P) > 0) then begin
    L := AppWaitConvertPath(P, True);
    Result := (L <> '') and AppWaitStartsWithAny(AnsiUppercase(L), Prefixes);
  end;
end;

{ True when A and B name the same file (case-insensitive, 8.3 names expanded). }
function AppWaitSameFile(const A, B: String): Boolean;
var
  LA, LB: String;
begin
  Result := AnsiUppercase(AppWaitPlainPath(A)) = AnsiUppercase(AppWaitPlainPath(B));
  if Result then
    Exit;
  LA := AppWaitConvertPath(AppWaitPlainPath(A), True);
  LB := AppWaitConvertPath(AppWaitPlainPath(B), True);
  Result := (LA <> '') and (AnsiUppercase(LA) = AnsiUppercase(LB));
end;

{ Lists the processes running from the app folder (Prefixes) into List, leaving out this Setup (SelfPid, and SelfExe,
  the Setup .exe that started it, in case it was started from inside the app folder). False when the list could not
  be read; List is then left as it was. }
function AppWaitList(const Prefixes: TArrayOfString; const SelfPid: Cardinal; const SelfExe: String;
  var List: TAppWaitProcesses): Boolean;
var
  Pids: TAppWaitPids;
  Found: TAppWaitProcesses;
  I, N: Integer;
  Buf, Path: String;
begin
  Result := False;
  try
    if not AppWaitAllPids(Pids) then begin
      Log('CertiFried: could not list the running processes (K32EnumProcesses error ' + IntToStr(DLLGetLastError) + ')');
      Exit;
    end;
    Buf := StringOfChar(' ', AppWaitPathChars);
    for I := 0 to GetArrayLength(Pids) - 1 do
      { 0 and 4 are the System Idle Process and System. }
      if (Pids[I] > 4) and (Pids[I] <> SelfPid) then begin
        Path := AppWaitImagePath(Pids[I], Buf);
        if (Path <> '') and AppWaitIsInside(Path, Prefixes) and not AppWaitSameFile(Path, SelfExe) then begin
          N := GetArrayLength(Found);
          SetArrayLength(Found, N + 1);
          Found[N].Pid := Pids[I];
          Found[N].Path := AppWaitPlainPath(Path);
          Found[N].Name := ExtractFileName(Found[N].Path);
        end;
      end;
    List := Found;
    Result := True;
  except
    Log('CertiFried: could not list the running processes: ' + GetExceptionMessage);
  end;
end;

{ "name (pid n), ..." for at most AppWaitMaxNamed processes, then "and n more". }
function AppWaitDescribe(const List: TAppWaitProcesses): String;
var
  I: Integer;
begin
  Result := '';
  for I := 0 to GetArrayLength(List) - 1 do begin
    if I = AppWaitMaxNamed then begin
      Result := Result + ' and ' + IntToStr(GetArrayLength(List) - AppWaitMaxNamed) + ' more';
      Exit;
    end;
    if I > 0 then
      Result := Result + ', ';
    Result := Result + List[I].Name + ' (pid ' + IntToStr(List[I].Pid) + ')';
  end;
end;

function AppWaitSeconds(const Ms: Int64): String;
begin
  Result := IntToStr(Ms div 1000) + '.' + IntToStr((Ms mod 1000) div 100);
end;

{ Logs each process of List that was not logged in the last AppWaitRepeatLogMs (LoggedPids/LoggedAt remember when). }
procedure AppWaitLogRunning(const List: TAppWaitProcesses; var LoggedPids: TAppWaitPids;
  var LoggedAt: TAppWaitTicks; const Tick: Int64);
var
  I, J, Found: Integer;
begin
  for I := 0 to GetArrayLength(List) - 1 do begin
    Found := -1;
    for J := 0 to GetArrayLength(LoggedPids) - 1 do
      if LoggedPids[J] = List[I].Pid then
        Found := J;
    if (Found < 0) or (Tick - LoggedAt[Found] >= AppWaitRepeatLogMs) then begin
      Log('CertiFried: still running from the app folder: ' + List[I].Name + ' (pid ' + IntToStr(List[I].Pid) +
        '), ' + List[I].Path);
      if Found < 0 then begin
        Found := GetArrayLength(LoggedPids);
        SetArrayLength(LoggedPids, Found + 1);
        SetArrayLength(LoggedAt, Found + 1);
        LoggedPids[Found] := List[I].Pid;
      end;
      LoggedAt[Found] := Tick;
    end;
  end;
end;

{ Waits, at most AppWaitTimeoutMs, until no process runs from AppDir any more. Never ends a process.
  True when none runs (any more), and also when the folder is unexpected or the processes cannot be listed: then the
  settings backup still stops the update if a file is in use. False when processes were still running at the time-out:
  StillRunning names them, and MainExeRunning tells whether MainExe (the app's own exe) is one of them. }
function AppWaitForExit(const AppDir, MainExe: String; var StillRunning: String; var MainExeRunning: Boolean): Boolean;
var
  Prefixes: TArrayOfString;
  List: TAppWaitProcesses;
  LoggedPids: TAppWaitPids;
  LoggedAt: TAppWaitTicks;
  Start, Tick, NextPoll: Int64;
  SelfPid: Cardinal;
  SelfExe: String;
  ShowPage: Boolean;
  I: Integer;
begin
  Result := True;
  StillRunning := '';
  MainExeRunning := False;
  if not AppWaitDirIsSafe(AppDir) then begin
    Log('CertiFried: not waiting for the app to exit: unexpected app folder ' + AppDir);
    Exit;
  end;
  AppWaitPrefixes(AppDir, Prefixes);
  SelfPid := AppWaitGetCurrentProcessId;
  SelfExe := ExpandConstant('{srcexe}');
  if not AppWaitList(Prefixes, SelfPid, SelfExe, List) then begin
    Log('CertiFried: not waiting for the app to exit');
    Exit;
  end;
  if GetArrayLength(List) = 0 then begin
    Log('CertiFried: no process is running from ' + AppDir);
    Exit;
  end;

  Start := AppWaitGetTickCount64;
  Log('CertiFried: waiting up to ' + IntToStr(AppWaitTimeoutMs div 1000) + ' s for ' + IntToStr(GetArrayLength(List)) +
    ' process(es) running from ' + AppDir + ' to exit');
  SetArrayLength(LoggedPids, 0);
  SetArrayLength(LoggedAt, 0);
  ShowPage := (AppWaitPage <> nil) and not WizardSilent;
  if ShowPage then
    AppWaitPage.Show;
  try
    repeat
      Tick := AppWaitGetTickCount64;
      AppWaitLogRunning(List, LoggedPids, LoggedAt, Tick - Start);
      if ShowPage then
        AppWaitPage.SetText('CertiFried Studio is still closing: ' + AppWaitDescribe(List) + '.',
          'Waited ' + IntToStr((Tick - Start) div 1000) + ' of ' + IntToStr(AppWaitTimeoutMs div 1000) + ' seconds.');
      NextPoll := Tick + AppWaitPollMs;
      while AppWaitGetTickCount64 < NextPoll do begin
        if ShowPage then
          AppWaitPage.Animate;
        Sleep(AppWaitSliceMs);
      end;
      { On a failed listing List keeps what was last seen; the time-out still applies. }
      AppWaitList(Prefixes, SelfPid, SelfExe, List);
    until (GetArrayLength(List) = 0) or (AppWaitGetTickCount64 - Start >= AppWaitTimeoutMs);
  finally
    if ShowPage then
      AppWaitPage.Hide;
  end;

  if GetArrayLength(List) = 0 then
    Log('CertiFried: the app''s processes exited; waited ' + AppWaitSeconds(AppWaitGetTickCount64 - Start) + ' s')
  else begin
    Result := False;
    StillRunning := AppWaitDescribe(List);
    for I := 0 to GetArrayLength(List) - 1 do
      if AppWaitSameFile(List[I].Path, MainExe) then
        MainExeRunning := True;
    Log('CertiFried: still running from ' + AppDir + ' after ' + AppWaitSeconds(AppWaitGetTickCount64 - Start) +
      ' s: ' + StillRunning);
  end;
end;
