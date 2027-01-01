; 静水空间 Windows 客户端安装程序（Inno Setup 6）
; CI 先执行 windeployqt 将运行库放入仓库根目录 dist，再调用本脚本。
#define MyAppName "静水空间"
#ifndef AppVersion
  #define AppVersion "1.8.0"
#endif
#define MyAppPublisher "JSSpace"
#define MyAppExeName "JSSpace.exe"
#ifndef ShellThumbprint
  #define ShellThumbprint ""
#endif

[Setup]
AppId={{8E4B1A2C-7C3D-4F5E-9A6B-1C2D3E4F5A6B}
AppName={#MyAppName}
AppVersion={#AppVersion}
AppVerName={#MyAppName} {#AppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\JSSpace
; 始终显示「选择目标位置」页，允许用户自定义安装目录；升级时默认沿用上次目录。
DisableDirPage=no
UsePreviousAppDir=yes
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
Name: "shelltrust"; Description: "安装 Windows 11 新版右键菜单（需管理员授权，在本机 TrustedPeople 信任本版静水空间签名证书，影响所有用户）"; MinVersion: 10.0.22000; Flags: unchecked dontinheritcheck
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "附加图标："; Flags: unchecked

[Files]
; dist 由 windeployqt 生成，包含 JSSpace.exe 与全部 Qt 运行库。
Source: "..\..\dist\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
; Windows 11 新版右键菜单（MSIX）的注册脚本。
Source: "register-shell-package.ps1"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
; 注册 Windows 11 新版一级右键菜单（自签名 MSIX，仅当前用户）。
; 必须先于旧版注册执行：成功后会写入 Win11Menu 标记，旧版项就不再写入，避免重复。
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\register-shell-package.ps1"" -AppDir ""{app}"" -TrustedThumbprint ""{#ShellThumbprint}"""; Tasks: shelltrust; Flags: runhidden waituntilterminated runasoriginaluser skipifsilent; StatusMsg: "正在注册 Windows 11 右键菜单..."
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\register-shell-package.ps1"" -AppDir ""{app}"""; Check: WizardSilent or (not WizardIsTaskSelected('shelltrust')); Flags: runhidden waituntilterminated runasoriginaluser; StatusMsg: "正在检查 Windows 11 右键菜单..."
; 注册旧版右键菜单（Windows 10 / Windows 11「显示更多选项」）。
Filename: "{app}\{#MyAppExeName}"; Parameters: "--install-shell-integration"; Flags: runhidden waituntilterminated runasoriginaluser; StatusMsg: "正在注册右键菜单..."
Filename: "{app}\{#MyAppExeName}"; Description: "运行 {#MyAppName}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -Command ""Get-AppxPackage -Name 'JSSpace.Shell' -ErrorAction SilentlyContinue | Remove-AppxPackage -ErrorAction SilentlyContinue; Get-ChildItem 'Cert:\CurrentUser\TrustedPeople','Cert:\CurrentUser\Root' -ErrorAction SilentlyContinue | Where-Object {{ $_.Subject -eq 'CN=JSSpace' }} | Remove-Item -ErrorAction SilentlyContinue"""; Flags: runhidden; RunOnceId: "RemoveShellPackage"
Filename: "{app}\{#MyAppExeName}"; Parameters: "--remove-shell-integration"; Flags: runhidden waituntilterminated; RunOnceId: "RemoveShellMenu"
