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
DefaultDirName={localappdata}\Programs\GProControl
DefaultGroupName=GProControl
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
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
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  StartupCommand: String;
begin
  if CurUninstallStep = usUninstall then
  begin
    if RegQueryStringValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run',
         'GProControl', StartupCommand) and
       (CompareText(StartupCommand, '"' + ExpandConstant('{app}\GProControl.exe') + '"') = 0) then
      RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'GProControl');
  end;
end;
