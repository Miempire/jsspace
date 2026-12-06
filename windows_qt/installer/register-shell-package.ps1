# 注册 Windows 11 新版右键菜单（带外部位置的 MSIX 稀疏包 + 自签名证书）。
#
# 由安装程序在安装结束后调用：只影响当前用户，不需要管理员权限。
# 稀疏包只提供包标识和 COM 注册，主程序仍在 {app} 目录；用 -ExternalLocation
# 让系统把包与安装目录关联起来。失败时安静退出，旧版菜单仍然可用。

param(
    [Parameter(Mandatory = $true)]
    [string]$AppDir
)

$ErrorActionPreference = 'Stop'

$packageName = 'JSSpace.Shell'
$msix = Join-Path $AppDir 'JSSpaceShell.msix'
$cer = Join-Path $AppDir 'JSSpaceShell.cer'
$exe = Join-Path $AppDir 'JSSpace.exe'

# Win11Menu 标记：置位后客户端只依赖新版菜单，不再注册旧版项（避免重复）。
# 先清掉可能残留的标记，只有本次注册成功才重新置位。
$shellKey = 'HKCU:\Software\JSSpace'
if (-not (Test-Path $shellKey)) {
    New-Item -Path $shellKey -Force | Out-Null
}
Remove-ItemProperty -Path $shellKey -Name 'Win11Menu' -ErrorAction SilentlyContinue

# 新版一级菜单只在 Windows 11（内部版本 22000+）存在。
if ([Environment]::OSVersion.Version.Build -lt 22000) {
    exit 0
}
# 包内是 x64 的 IExplorerCommand DLL，ARM64 的资源管理器无法加载，
# 这类机器只保留旧版菜单。
if ($env:PROCESSOR_ARCHITECTURE -ne 'AMD64') {
    exit 0
}
if (-not (Test-Path $msix) -or -not (Test-Path $exe)) {
    exit 0
}

function Install-Certificate([string]$store) {
    if (Test-Path $cer) {
        Import-Certificate -FilePath $cer -CertStoreLocation $store -ErrorAction SilentlyContinue | Out-Null
    }
}

function Register-Package {
    Add-AppxPackage -Path $msix -ExternalLocation $AppDir `
        -ForceUpdateFromAnyVersion -ErrorAction Stop
}

$registered = $false
# 先信任到 TrustedPeople；个别系统还会校验根证书，失败时再试 Root。
foreach ($store in @('Cert:\CurrentUser\TrustedPeople', 'Cert:\CurrentUser\Root')) {
    Install-Certificate $store
    try {
        Register-Package
        $registered = $true
        break
    } catch {
        # 同版本已注册或指向旧安装目录时会报错：移除旧包后重试一次。
        try {
            Get-AppxPackage -Name $packageName -ErrorAction SilentlyContinue |
                Remove-AppxPackage -ErrorAction SilentlyContinue
            Register-Package
            $registered = $true
            break
        } catch {
        }
    }
}

if ($registered) {
    New-ItemProperty -Path $shellKey -Name 'Win11Menu' -Value 1 -PropertyType DWord -Force |
        Out-Null
    exit 0
}
exit 1
