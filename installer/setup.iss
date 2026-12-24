; build.ps1 -Installer compiles this file and gives it the version.
#ifndef Version
  #error Run build.ps1 -Installer
#endif
; The names can be changed to try the installer beside an installed widget.
#ifndef Name
  #define Name "BloodWidget"
#endif
#ifndef OldTitle
  #define OldTitle "Widget"
#endif
#ifndef StartLink
  #define StartLink "Blood Widget"
#endif
#ifndef Program
  #define Program "..\widget.exe"
#endif
#define Site "https://github.com/Camilo404/BloodWidget"

[Setup]
AppId={#Name}
AppName={#Name}
AppVersion={#Version}
AppVerName={#Name} {#Version}
AppPublisher=Camilo404
AppPublisherURL={#Site}
AppSupportURL={#Site}/issues
AppUpdatesURL={#Site}/releases
VersionInfoVersion={#Version}
DefaultDirName={localappdata}\Programs\{#Name}
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
ShowLanguageDialog=no
UsePreviousTasks=no
CloseApplications=no
SetupIconFile=widget.ico
WizardSmallImageFile=..\docs\icon.png
UninstallDisplayIcon={app}\{#Name}.exe
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
OutputDir=..
OutputBaseFilename={#Name}-Setup

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "es"; MessagesFile: "compiler:Languages\Spanish.isl"

[CustomMessages]
en.StartTask=Start with Windows
es.StartTask=Iniciar con Windows
en.UpdatesTask=Tell me about new versions (asks GitHub once a day)
es.UpdatesTask=Avisarme de versiones nuevas (pregunta a GitHub una vez al día)
en.StillOpen=The widget is still open. Close it and try again.
es.StillOpen=El widget sigue abierto. Ciérralo y vuelve a intentarlo.
en.ForgetData=Delete your settings and the position of the widget too?
es.ForgetData=¿Borrar también tus ajustes y la posición del widget?

[Tasks]
Name: "start"; Description: "{cm:StartTask}"; Check: FirstInstall
Name: "updates"; Description: "{cm:UpdatesTask}"; Check: FirstInstall

[Files]
Source: "{#Program}"; DestDir: "{app}"; DestName: "{#Name}.exe"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion

[Icons]
Name: "{userprograms}\{#Name}"; Filename: "{app}\{#Name}.exe"; WorkingDir: "{app}"
Name: "{userstartup}\{#StartLink}"; Filename: "{app}\{#Name}.exe"; WorkingDir: "{app}"; Tasks: start

[Run]
Filename: "{app}\{#Name}.exe"; WorkingDir: "{app}"; Description: "{cm:LaunchProgram,{#Name}}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: files; Name: "{localappdata}\{#Name}\{#Name}-Setup.exe"

[Code]
const
  WM_CLOSE = $0010;
  WINDOW_CLASS = 'BloodUiWindowClass';
  WAIT_STEPS = 100;
  STEP_MS = 100;

var
  First, Closed, Installed: Boolean;

function FindWindowW(ClassName, Title: String): HWND;
  external 'FindWindowW@user32.dll stdcall';

function FirstInstall: Boolean;
begin
  Result := First;
end;

function Updating: Boolean;
begin
  Result := ExpandConstant('{param:UPDATE|0}') = '1';
end;

procedure AskToClose(Title: String);
var
  Window: HWND;
begin
  Window := FindWindowW(WINDOW_CLASS, Title);
  if Window <> 0 then PostMessage(Window, WM_CLOSE, 0, 0);
end;

function CloseWidget: Boolean;
var
  I: Integer;
begin
  for I := 0 to WAIT_STEPS - 1 do begin
    if not CheckForMutexes('Local\{#Name}.SingleInstance') then begin
      Result := True;
      exit;
    end;
    Closed := True;
    if I mod 20 = 0 then begin
      AskToClose('{#Name}');
      AskToClose('{#OldTitle}');
    end;
    Sleep(STEP_MS);
  end;
  Result := False;
end;

function InitializeSetup: Boolean;
begin
  First := not RegKeyExists(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{#Name}_is1');
  Result := True;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  if not CloseWidget then Result := CustomMessage('StillOpen');
end;

procedure TurnUpdatesOn;
var
  Folder: String;
  Lines, Kept: TArrayOfString;
  I, N: Integer;
begin
  Folder := ExpandConstant('{localappdata}\{#Name}');
  LoadStringsFromFile(Folder + '\settings.txt', Lines);
  SetArrayLength(Kept, GetArrayLength(Lines) + 1);
  N := 0;
  for I := 0 to GetArrayLength(Lines) - 1 do
    if (Trim(Lines[I]) <> '') and (Pos('updates ', Lines[I]) <> 1) then begin
      Kept[N] := Lines[I];
      N := N + 1;
    end;
  Kept[N] := 'updates on';
  SetArrayLength(Kept, N + 1);
  if ForceDirectories(Folder) then SaveStringsToFile(Folder + '\settings.txt', Kept, False);
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then begin
    Installed := True;
    if WizardIsTaskSelected('updates') then TurnUpdatesOn;
  end;
end;

{ An update opens the widget again, and so does one that failed after closing it. }
procedure DeinitializeSetup;
var
  Code: Integer;
  Exe: String;
begin
  if not Closed or (Installed and not Updating) then exit;
  Exe := ExpandConstant('{localappdata}\Programs\{#Name}\{#Name}.exe');
  if Installed then Exe := ExpandConstant('{app}\{#Name}.exe');
  if FileExists(Exe) then Exec(Exe, '', ExtractFileDir(Exe), SW_SHOWNORMAL, ewNoWait, Code);
end;

function InitializeUninstall: Boolean;
begin
  Result := CloseWidget;
  if not Result then SuppressibleMsgBox(CustomMessage('StillOpen'), mbError, MB_OK, IDOK);
end;

procedure RemoveStartLink;
var
  Path, Target: String;
  Shell, Link: Variant;
begin
  Path := ExpandConstant('{userstartup}\{#StartLink}.lnk');
  if not FileExists(Path) then exit;
  try
    Shell := CreateOleObject('WScript.Shell');
    Link := Shell.CreateShortcut(Path);
    Target := Link.TargetPath;
  except
    exit;
  end;
  if CompareText(Target, ExpandConstant('{app}\{#Name}.exe')) = 0 then DeleteFile(Path);
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
begin
  if Step = usUninstall then RemoveStartLink;
  if (Step = usPostUninstall) and DirExists(ExpandConstant('{localappdata}\{#Name}')) then
    if SuppressibleMsgBox(CustomMessage('ForgetData'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDNO) = IDYES then
      DelTree(ExpandConstant('{localappdata}\{#Name}'), True, True, True);
end;
