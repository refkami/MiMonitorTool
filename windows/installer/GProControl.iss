#ifndef AppVersion
  #define AppVersion "1.1.0"
#endif
#ifndef SourceDir
  #error SourceDir must point to the staged application directory.
#endif
#ifndef OutputDir
  #error OutputDir must point to the package output directory.
#endif

[Setup]
AppId={{B7C4E912-3D51-4F2A-8C19-9E71A3C84F22}
AppName=GProControl
AppVersion={#AppVersion}
AppPublisher=GProControl contributors
#ifdef NativeMic
DefaultDirName={autopf}\GProControl
PrivilegesRequired=admin
DisableDirPage=yes
UsePreviousAppDir=no
MinVersion=10.0.22000
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
#else
DefaultDirName={localappdata}\Programs\GProControl
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
#endif
DefaultGroupName=GProControl
DisableProgramGroupPage=yes
AppMutex=Local\GProControl.Tray.SingleInstance
UninstallDisplayIcon={app}\GProControl.exe
SetupIconFile=..\Assets\AppIcon.ico
LicenseFile=..\..\LICENSE
OutputDir={#OutputDir}
OutputBaseFilename=GProControl-{#AppVersion}-Windows-x64-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\GProControl"; Filename: "{app}\GProControl.exe"
Name: "{autodesktop}\GProControl"; Filename: "{app}\GProControl.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\GProControl.exe"; Description: "Launch GProControl"; Flags: nowait postinstall skipifsilent

[Code]
#ifdef NativeMic
var
  DriverRestart: Boolean;

procedure ConfigureMic(Action: String);
var
  ExitCode: Integer;
  Helper: String;
begin
  Helper := ExpandConstant('{app}\NativeMic\GProMicSetup.exe');
  if not Exec(Helper, Action, ExtractFileDir(Helper), SW_HIDE, ewWaitUntilTerminated, ExitCode) then
    MsgBox('Could not start microphone setup. Error ' + IntToStr(ExitCode), mbError, MB_OK)
  else if ExitCode = 3010 then
    DriverRestart := True
  else if ExitCode <> 0 then
    MsgBox('Microphone driver ' + Action + ' failed. Error ' + IntToStr(ExitCode), mbError, MB_OK);
end;

procedure CurStepChanged(Step: TSetupStep);
begin
  if Step = ssPostInstall then ConfigureMic('install');
end;

function NeedRestart(): Boolean;
begin
  Result := DriverRestart;
end;

function UninstallNeedRestart(): Boolean;
begin
  Result := DriverRestart;
end;
#endif

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  StartupCommand: String;
begin
  if CurUninstallStep = usUninstall then
  begin
#ifdef NativeMic
    ConfigureMic('remove');
#endif
    if RegQueryStringValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run',
         'GProControl', StartupCommand) and
       (CompareText(StartupCommand, '"' + ExpandConstant('{app}\GProControl.exe') + '"') = 0) then
      RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'GProControl');
  end;
end;
