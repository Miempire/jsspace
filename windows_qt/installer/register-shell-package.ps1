# 注册 Windows 11 新版右键菜单（稀疏包：COM 代理 DLL + fileExplorerContextMenus）。
#
# 由安装程序在安装结束后调用：只影响当前用户，不需要管理员权限。
# 依次尝试两条路径：
#   1. 松散清单注册（Add-AppxPackage -Register）：不校验签名，Windows 11 默认
#      允许侧加载，成功率最高；
#   2. 签名 MSIX（dist 里的 JSSpaceShell.msix + .cer）：松散注册失败时兜底。
# 只有确认包已注册后才写 HKCU\Software\JSSpace\Win11Menu=1，客户端据此决定
# 是否停用旧版菜单；注册失败时保留旧版菜单，避免用户彻底没有右键入口。

param(
    [Parameter(Mandatory = $true)]
    [string]$AppDir
)

$ErrorActionPreference = 'Stop'

$packageName = 'JSSpace.Shell'
$msix = Join-Path $AppDir 'JSSpaceShell.msix'
$cer = Join-Path $AppDir 'JSSpaceShell.cer'
$exe = Join-Path $AppDir 'JSSpace.exe'
$manifest = Join-Path $AppDir 'shell-package\AppxManifest.xml'

$logDir = Join-Path $env:LOCALAPPDATA 'JSSpace'
New-Item -ItemType Directory -Force $logDir | Out-Null
$logFile = Join-Path $logDir 'shell-register.log'

function Write-Log([string]$message) {
    $line = ('[{0}] {1}' -f (Get-Date).ToString('yyyy-MM-dd HH:mm:ss'), $message)
    Add-Content -Path $logFile -Value $line -Encoding UTF8 -ErrorAction SilentlyContinue
}

Write-Log "=== 开始注册 Windows 11 右键菜单（AppDir=$AppDir） ==="

# Win11Menu 标记：置位后客户端只依赖新版菜单，不再注册旧版项（避免重复）。
# 先清掉可能残留的标记，只有本次注册成功才重新置位。
$shellKey = 'HKCU:\Software\JSSpace'
if (-not (Test-Path $shellKey)) {
    New-Item -Path $shellKey -Force | Out-Null
}
Remove-ItemProperty -Path $shellKey -Name 'Win11Menu' -ErrorAction SilentlyContinue

# 新版一级菜单只在 Windows 11（内部版本 22000+）存在。
$build = [Environment]::OSVersion.Version.Build
if ($build -lt 22000) {
    Write-Log "系统版本 $build 不支持新版菜单，跳过"
    exit 0
}
# 包内是 x64 的 IExplorerCommand DLL，ARM64 的资源管理器无法加载，
# 这类机器只保留旧版菜单。
if ($env:PROCESSOR_ARCHITECTURE -ne 'AMD64') {
    Write-Log "处理器架构 $env:PROCESSOR_ARCHITECTURE 不支持，跳过"
    exit 0
}
if (-not (Test-Path $exe)) {
    Write-Log "缺少主程序 $exe"
    exit 1
}

function Get-ShellPackage {
    try {
        return Get-AppxPackage -Name $packageName -ErrorAction SilentlyContinue
    } catch {
        return $null
    }
}

function Remove-ShellPackage {
    try {
        Get-AppxPackage -Name $packageName -ErrorAction SilentlyContinue |
            Remove-AppxPackage -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 400
    } catch {
        Write-Log "移除旧包失败：$($_.Exception.Message)"
    }
}

function Install-Certificate([string]$store) {
    if (-not (Test-Path $cer)) {
        return
    }
    try {
        $imported = Import-Certificate -FilePath $cer -CertStoreLocation $store -ErrorAction Stop
        Write-Log "证书已导入 $store"
        # 每次构建都会生成新的自签名证书，导入后清理历史版本残留的 CN=JSSpace 旧证书，
        # 只保留本次安装的证书，避免每次更新在证书存储里堆积。
        $keepThumb = $null
        if ($imported -and $imported.Thumbprint) {
            $keepThumb = $imported.Thumbprint
        } else {
            $keepThumb = (New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($cer)).Thumbprint
        }
        $storeName = $store -replace '^Cert:\\CurrentUser\\', ''
        $oldCerts = @(Get-ChildItem $store -ErrorAction SilentlyContinue |
            Where-Object { $_.Subject -eq 'CN=JSSpace' -and $_.Thumbprint -ne $keepThumb })
        foreach ($item in $oldCerts) {
            # 用户根存储不能用 Remove-Item 删除（系统限制），统一用 certutil。
            & certutil.exe -user -delstore $storeName $item.Thumbprint *> $null
            if ($LASTEXITCODE -eq 0) {
                Write-Log "已清理旧证书 $($item.Thumbprint)"
            }
        }
    } catch {
        Write-Log "证书导入失败 $store：$($_.Exception.Message)"
    }
}

# 路径 1：松散清单注册，不校验签名。
function Register-Loose {
    if (-not (Test-Path $manifest)) {
        Write-Log "缺少松散清单 $manifest"
        return $false
    }
    try {
        Add-AppxPackage -Register $manifest -ExternalLocation $AppDir -ErrorAction Stop
        Write-Log '松散清单注册成功'
        return $true
    } catch {
        Write-Log "松散清单注册失败：$($_.Exception.Message)"
        return $false
    }
}

# 路径 2：签名 MSIX（证书随包分发，仅当前用户信任）。
function Register-Signed {
    if (-not (Test-Path $msix)) {
        Write-Log "缺少 MSIX $msix"
        return $false
    }
    foreach ($store in @('Cert:\CurrentUser\TrustedPeople', 'Cert:\CurrentUser\Root')) {
        Install-Certificate $store
        try {
            Add-AppxPackage -Path $msix -ExternalLocation $AppDir `
                -ForceUpdateFromAnyVersion -ErrorAction Stop
            Write-Log "MSIX 注册成功（$store）"
            return $true
        } catch {
            Write-Log "MSIX 注册失败（$store）：$($_.Exception.Message)"
        }
    }
    return $false
}

$registered = Register-Loose
if (-not $registered) {
    $registered = Register-Signed
}
if (-not $registered) {
    # 同版本或指向旧安装目录的残留包会让注册一直失败，清掉后重试一轮。
    Write-Log '首次注册失败，清理旧包后重试'
    Remove-ShellPackage
    $registered = (Register-Loose) -or (Register-Signed)
}

$package = Get-ShellPackage
if ($registered -and $package) {
    Write-Log "注册完成：$($package.PackageFullName) 位置 $($package.InstallLocation)"
    New-ItemProperty -Path $shellKey -Name 'Win11Menu' -Value 1 -PropertyType DWord -Force |
        Out-Null
    exit 0
}

Write-Log '新版右键菜单注册失败，保留旧版菜单'
exit 1
