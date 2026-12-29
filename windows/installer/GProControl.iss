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

#ifdef UsbMicrophone
Name: "usbmic"; Description: "USB microphone / 显示器麦克风 (USBip 0.9.8.1 x64)"; GroupDescription: "Optional driver / 可选驱动（会重启 USB 集线器，请先保存工作并安全弹出移动硬盘，安装后重启电脑）"; Flags: unchecked; Check: CanInstallUsb
#endif

[Files]
#ifdef UsbMicrophone
Source: "..\build\usbmic\USBip-0.9.8.1-x64.exe"; Flags: dontcopy nocompression
Source: "..\usbmic\LICENSE-usbip.txt"; DestDir: "{app}"; Flags: ignoreversion
#endif
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\GProControl"; Filename: "{app}\GProControl.exe"
Name: "{autodesktop}\GProControl"; Filename: "{app}\GProControl.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\GProControl.exe"; Description: "Launch GProControl"; Flags: nowait postinstall skipifsilent

[Code]
#ifdef UsbMicrophone
var
  UsbReboot: Boolean;

function CanInstallUsb(): Boolean;
begin
  Result := IsX64 and (not WizardSilent) and
    (not FileExists(ExpandConstant('{pf64}\USBip\usbip.exe'))) and
    (not RegKeyExists(HKLM64, 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{199505b0-b93d-4521-a8c7-897818e0205a}_is1'));
end;

procedure CurStepChanged(Step: TSetupStep);
var
  DriverPath: String;
  Code: Integer;
begin
  if (Step = ssPostInstall) and WizardIsTaskSelected('usbmic') and CanInstallUsb() then
  begin
    ExtractTemporaryFile('USBip-0.9.8.1-x64.exe');
    DriverPath := ExpandConstant('{tmp}\USBip-0.9.8.1-x64.exe');
    if CompareText(GetSHA256OfFile(DriverPath), '38cad6d4432b52d5bb9409d9ad03b72fdffc4ada4cd3a48fbeca1a2752a8518a') <> 0 then
      RaiseException('USBip integrity check failed.');
    if not ShellExec('runas', DriverPath, '/SILENT /NORESTART /TYPE=compact /RESTARTEXITCODE=3010', '', SW_SHOW, ewWaitUntilTerminated, Code) then
      MsgBox('USBip 未安装。可重新运行安装包。', mbError, MB_OK)
    else if Code = 3010 then
      UsbReboot := True
    else if Code <> 0 then
      MsgBox('USBip 安装失败，错误码 ' + IntToStr(Code), mbError, MB_OK);
  end;
end;

function NeedRestart(): Boolean;
begin
  Result := UsbReboot;
end;
#endif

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
