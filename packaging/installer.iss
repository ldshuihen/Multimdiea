; Inno Setup script for Multimedia Workbench V3.0
[Setup]
AppName=本地多媒体工作台
AppVersion=3.0.0
AppPublisher=MultimediaWorkbench
DefaultDirName={autopf}\MultimediaWorkbench
DefaultGroupName=本地多媒体工作台
OutputDir=..\dist
OutputBaseFilename=MultimediaWorkbench-Setup-3.0.0-win64
Compression=lzma2/normal
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
SetupIconFile=..\resources\app.ico
UninstallDisplayIcon={app}\MultimediaWorkbench.exe
WizardStyle=modern

[Languages]
Name: "chinesesimplified"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "附加任务:"
Name: "contextmenu"; Description: "添加右键菜单「用本地多媒体工作台打开」"; GroupDescription: "附加任务:"; Flags: unchecked

[Files]
Source: "..\dist\portable\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\本地多媒体工作台"; Filename: "{app}\MultimediaWorkbench.exe"
Name: "{autodesktop}\本地多媒体工作台"; Filename: "{app}\MultimediaWorkbench.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Classes\*\shell\MultimediaWorkbench"; ValueType: string; ValueData: "用本地多媒体工作台打开"; Tasks: contextmenu; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\*\shell\MultimediaWorkbench\command"; ValueType: string; ValueData: """{app}\MultimediaWorkbench.exe"" ""%1"""; Tasks: contextmenu

[Run]
Filename: "{app}\MultimediaWorkbench.exe"; Description: "立即启动 本地多媒体工作台"; Flags: nowait postinstall skipifsilent
