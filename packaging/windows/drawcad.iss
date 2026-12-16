; Inno Setup script for DrawCAD. Built by build.ps1, which passes
; AppVersion, StageDir (runtime with DrawCAD installed) and SourceRoot.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif

[Setup]
AppId={{6F0B5C1E-7D2A-4C8E-9B61-3E0D4A7C2F15}
AppName=DrawCAD
AppVersion={#AppVersion}
AppPublisher=DrawCAD
DefaultDirName={localappdata}\Programs\DrawCAD
DefaultGroupName=DrawCAD
PrivilegesRequired=lowest
DisableProgramGroupPage=yes
OutputBaseFilename=DrawCAD-Setup-{#AppVersion}
Compression=lzma2/max
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
WizardStyle=modern
; a new version installs over the old one: same folder, no questions asked again
UsePreviousAppDir=yes
UsePreviousTasks=yes
DisableDirPage=auto
DisableReadyPage=yes
; updates install over the running version: close DrawCAD first, do not restart Windows
CloseApplications=force
RestartApplications=no
UninstallDisplayName=DrawCAD {#AppVersion}
UninstallDisplayIcon={app}\drawcad.ico
SetupIconFile={#SourceRoot}\packaging\windows\drawcad.ico

[Files]
Source: "{#StageDir}\runtime\*"; DestDir: "{app}\runtime"; Flags: recursesubdirs createallsubdirs ignoreversion
Source: "{#SourceRoot}\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceRoot}\packaging\windows\drawcad.ico"; DestDir: "{app}"; Flags: ignoreversion

[InstallDelete]
; a new version replaces the old runtime completely
Type: filesandordirs; Name: "{app}\runtime"

[Icons]
Name: "{group}\DrawCAD"; Filename: "{app}\runtime\pythonw.exe"; Parameters: "-I -m drawcad"; WorkingDir: "{userdocs}"; IconFilename: "{app}\drawcad.ico"
Name: "{userdesktop}\DrawCAD"; Filename: "{app}\runtime\pythonw.exe"; Parameters: "-I -m drawcad"; WorkingDir: "{userdocs}"; IconFilename: "{app}\drawcad.ico"; Tasks: desktopicon

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; Flags: unchecked

[Run]
Filename: "{app}\runtime\pythonw.exe"; Parameters: "-I -m drawcad"; Description: "Start DrawCAD"; Flags: nowait postinstall skipifsilent
; silent update started from inside DrawCAD (/relaunch=1): start the new version
Filename: "{app}\runtime\pythonw.exe"; Parameters: "-I -m drawcad"; WorkingDir: "{userdocs}"; Flags: nowait; Check: ShouldRelaunch

[UninstallDelete]
Type: filesandordirs; Name: "{app}\runtime"

[Code]
function IsUpgrade(): Boolean;
begin
  Result := RegKeyExists(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{6F0B5C1E-7D2A-4C8E-9B61-3E0D4A7C2F15}_is1');
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  // an update keeps the earlier choices (folder, desktop shortcut)
  Result := IsUpgrade() and (PageID = wpSelectTasks);
end;

function ShouldRelaunch(): Boolean;
begin
  Result := ExpandConstant('{param:relaunch|0}') = '1';
end;
