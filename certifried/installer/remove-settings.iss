[Code]
// The uninstaller's "Remove my settings" (Task 4.3, spec 10.7), shared by certifried-studio.iss and its focused test
// certifried/tests/remove-settings-test.iss. [Code] only; no Setup or uninstall events are defined here.
//
// Only ever %APPDATA%\certifried-studio-app, resolved from the per-user %APPDATA% the caller passes in. Never
// %APPDATA%\obs-studio, never %APPDATA%\CertiFried Studio (Electron Studio's), never anything next to them. When the
// resolved path is empty, a drive or share root, not an absolute path, or does not end in \certifried-studio-app right
// under that %APPDATA%, nothing is deleted and the Setup log says why.
//
// The file starts with [Code], with no ";" comments before it: it is included right after app-wait.iss, whose [Code]
// section would read them as Pascal.

const
  RemoveSettingsFolderName = 'certifried-studio-app';
  { /REMOVESETTINGS=1 on the uninstaller's command line: a silent uninstall removes the settings too. }
  RemoveSettingsParam = 'REMOVESETTINGS';

{ The value of /<Name>=<value> on this program's command line (name case-insensitive; the first one counts), or
  Default. ParamStr works in the uninstaller as well: it hands its own command line on to its second phase. }
function CmdLineValue(const Name, Default: String): String;
var
  I: Integer;
  P, Prefix: String;
begin
  Result := Default;
  Prefix := '/' + Lowercase(Name) + '=';
  for I := 1 to ParamCount do begin
    P := ParamStr(I);
    if Lowercase(Copy(P, 1, Length(Prefix))) = Prefix then begin
      Result := Copy(P, Length(Prefix) + 1, Length(P));
      Exit;
    end;
  end;
end;

{ /REMOVESETTINGS=1 (also yes or true). Anything else, or no such switch, keeps the settings. }
function RemoveSettingsRequestedOnCmdLine: Boolean;
var
  V: String;
begin
  V := Lowercase(Trim(CmdLineValue(RemoveSettingsParam, '')));
  Result := (V = '1') or (V = 'yes') or (V = 'true');
end;

function IsAsciiLetter(const C: Char): Boolean;
begin
  Result := ((C >= 'A') and (C <= 'Z')) or ((C >= 'a') and (C <= 'z'));
end;

{ Number of path components after the root: 'C:\a\b' -> 2 (root 'C:\'), '\\server\share\a' -> 1 (root
  '\\server\share\'). -1 when Path is neither a local absolute path nor a UNC path, or has an empty, '.' or '..'
  component, a wildcard, or a ':' after the drive. }
function PathDepthBelowRoot(const Path: String): Integer;
var
  Rest, Part: String;
  P, I, Skip: Integer;
begin
  Result := -1;
  if (Length(Path) >= 3) and IsAsciiLetter(Path[1]) and (Path[2] = ':') and (Path[3] = '\') then
    Skip := 3
  else if (Length(Path) > 2) and (Copy(Path, 1, 2) = '\\') and (Copy(Path, 1, 4) <> '\\?\') and
     (Copy(Path, 1, 4) <> '\\.\') then begin
    { \\server\share\ is the root. }
    P := Pos('\', Copy(Path, 3, Length(Path)));
    if P <= 1 then
      Exit;
    Rest := Copy(Path, 3 + P, Length(Path));
    I := Pos('\', Rest);
    if I = 1 then
      Exit;
    if I = 0 then begin
      if Rest = '' then
        Exit;
      Result := 0;
      Exit;
    end;
    Skip := 2 + P + I;
  end
  else
    Exit;
  for I := 1 to Length(Path) do
    if (Path[I] = '*') or (Path[I] = '?') or (Path[I] = '/') or ((Path[I] = ':') and (I <> 2)) or
       (Path[I] = '"') or (Path[I] = '<') or (Path[I] = '>') or (Path[I] = '|') or (Ord(Path[I]) < 32) then
      Exit;
  Rest := Copy(Path, Skip + 1, Length(Path));
  Result := 0;
  while Rest <> '' do begin
    P := Pos('\', Rest);
    if P = 0 then begin
      Part := Rest;
      Rest := '';
    end
    else begin
      Part := Copy(Rest, 1, P - 1);
      Rest := Copy(Rest, P + 1, Length(Rest));
      if Rest = '' then begin
        { A trailing backslash. }
        Result := -1;
        Exit;
      end;
    end;
    if (Part = '') or (Part = '.') or (Part = '..') then begin
      Result := -1;
      Exit;
    end;
    Result := Result + 1;
  end;
end;

{ The settings folder for the per-user %APPDATA% in AppDataDir (the caller's expanded userappdata constant), in Dir,
  and '' when it may be removed; otherwise why not (Dir is then '' too). }
function SettingsRemovalRefusal(const AppDataDir: String; var Dir: String): String;
var
  Base, Suffix: String;
begin
  Dir := '';
  Base := Trim(AppDataDir);
  if Base = '' then begin
    Result := 'the user''s application data folder (%APPDATA%) is not set';
    Exit;
  end;
  if (Length(Base) > 3) and (Base[Length(Base)] = '\') then
    Base := Copy(Base, 1, Length(Base) - 1);
  if PathDepthBelowRoot(Base) < 0 then begin
    Result := '%APPDATA% is not an absolute local or network folder: ' + Base;
    Exit;
  end;
  if PathDepthBelowRoot(Base) = 0 then begin
    Result := '%APPDATA% is a drive or share root: ' + Base;
    Exit;
  end;
  Dir := Base + '\' + RemoveSettingsFolderName;
  Suffix := '\' + RemoveSettingsFolderName;
  if (PathDepthBelowRoot(Dir) < 2) or
     (CompareText(Copy(Dir, Length(Dir) - Length(Suffix) + 1, Length(Suffix)), Suffix) <> 0) then begin
    Result := 'the settings folder does not end in ' + Suffix + ': ' + Dir;
    Dir := '';
    Exit;
  end;
  Result := '';
end;

{ \\?\C:\... or \\?\UNC\server\share\..., so DelTree also reaches paths longer than 260 characters. }
function LongPathForm(const Path: String): String;
begin
  if Copy(Path, 1, 2) = '\\' then
    Result := '\\?\UNC\' + Copy(Path, 3, Length(Path))
  else
    Result := '\\?\' + Path;
end;

{ True when Path itself (not what it points to) is a junction or symbolic link. }
function IsReparsePoint(const Path: String): Boolean;
var
  FindRec: TFindRec;
begin
  Result := False;
  if FindFirst(Path, FindRec) then begin
    try
      Result := (FindRec.Attributes and FILE_ATTRIBUTE_REPARSE_POINT) <> 0;
    finally
      FindClose(FindRec);
    end;
  end;
end;

{ Removes %APPDATA%\certifried-studio-app for the %APPDATA% in AppDataDir, and nothing else. No command shell is
  involved. Logs every decision.
  - The folder itself is a junction or symbolic link: only the link is removed; the folder it points to is never
    entered or changed. Note says so.
  - Otherwise DelTree, which never follows a junction or symbolic link inside the folder (it removes the link itself);
    what it leaves (paths over 260 characters, as in a settings backup of the obs-browser profile) goes with a second
    DelTree on the \\?\ form of the same path.
  True when nothing of the folder is left at that path afterwards (or it was never there). False when the removal was
  refused or part of the folder is still there. Note is '' when all went as asked; otherwise it is what to tell the
  person (refused and why, only a link removed, or not fully removed). }
function RemoveSettingsFolderIn(const AppDataDir: String; var Note: String): Boolean;
var
  Dir, Why: String;
begin
  Result := False;
  Note := '';
  Why := SettingsRemovalRefusal(AppDataDir, Dir);
  if Why <> '' then begin
    Log('CertiFried: settings not removed: ' + Why);
    Note := 'Your CertiFried Studio settings were not removed: ' + Why + '.';
    Exit;
  end;
  if IsReparsePoint(Dir) then begin
    Log('CertiFried: ' + Dir + ' is a link to another folder; removing only the link, never what it points to');
    Result := RemoveDir(Dir) or not (DirExists(Dir) or IsReparsePoint(Dir));
    if Result then begin
      Log('CertiFried: settings link removed: ' + Dir + ' (the folder it pointed to was not changed)');
      Note := Dir + ' was a link to another folder. Only the link was removed; the files in the folder it pointed ' +
        'to were not changed.';
    end
    else begin
      Log('CertiFried: could not remove the settings link ' + Dir);
      Note := 'Your CertiFried Studio settings were not removed: ' + Dir + ' is a link to another folder, and the ' +
        'link could not be removed.';
    end;
    Exit;
  end;
  if not DirExists(Dir) then begin
    Log('CertiFried: no settings folder to remove at ' + Dir);
    Result := True;
    Exit;
  end;
  Log('CertiFried: removing the settings folder ' + Dir);
  if not DelTree(Dir, True, True, True) and DirExists(Dir) then begin
    Log('DelTree left part of ' + Dir + '; removing the rest through its \\?\ form (long paths)');
    DelTree(LongPathForm(Dir), True, True, True);
  end;
  Result := not DirExists(Dir);
  if Result then
    Log('CertiFried: settings folder removed: ' + Dir)
  else begin
    Log('CertiFried: could not fully remove ' + Dir + ' (a file in it may be in use or read-only)');
    Note := 'Some of your CertiFried Studio settings could not be removed (a file may be in use). What is left is in ' +
      Dir + '; you can delete it yourself.';
  end;
end;
