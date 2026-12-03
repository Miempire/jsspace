; 静水空间 Windows 客户端安装程序（Inno Setup 6）
; CI 先执行 windeployqt 将运行库放入仓库根目录 dist，再调用本脚本。
#define MyAppName "静水空间"
#ifndef AppVersion
  #define AppVersion "1.1.15.2"
#endif
#define MyAppPublisher "JSSpace"
#define MyAppExeName "JSSpace.exe"

[Setup]
AppId={{8E4B1A2C-7C3D-4F5E-9A6B-1C2D3E4F5A6B}
AppName={#MyAppName}
AppVersion={#AppVersion}
AppVerName={#MyAppName} {#AppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\JSSpace
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
OutputDir=..\..\dist
OutputBaseFilename=JSSpace-windows-setup
SetupIconFile=..\resources\app.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
Compression=lzma2/ultra64
; 安装包内包含 x64 与 arm64 两套代理内核，ARM64 设备由系统模拟层运行客户端外壳
ArchitecturesAllowed=x64compatible
SolidCompression=yes
WizardStyle=modern
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
CloseApplications=yes
VersionInfoVersion={#AppVersion}
VersionInfoDescription={#MyAppName} 安装程序

#ifdef ChineseLanguage
[Languages]
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"
#endif

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "附加图标："; Flags: unchecked

[Files]
; dist 由 windeployqt 生成，包含 JSSpace.exe 与全部 Qt 运行库。
Source: "..\..\dist\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "运行 {#MyAppName}"; Flags: nowait postinstall skipifsilent
