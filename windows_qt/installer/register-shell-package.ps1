param(
    [Parameter(Mandatory = $true)]
    [string]$AppDir,
    [string]$TrustedThumbprint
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

function Install-Certificate {
    $cert = Get-PfxCertificate -FilePath $cer
    $signature = Get-AuthenticodeSignature -LiteralPath $msix
    if ($TrustedThumbprint -notmatch '^[0-9A-F]{40}$' -or
        $cert.Thumbprint -ne $TrustedThumbprint -or $cert.Subject -ne 'CN=JSSpace' -or
        $signature.SignerCertificate.Thumbprint -ne $TrustedThumbprint -or
        $signature.Status -notin @('Valid', 'NotTrusted', 'UnknownError')) {
        throw '安装包签名与预期证书不匹配'
    }
    $data = [Convert]::ToBase64String($cert.RawData)
    $code = @"
`$ErrorActionPreference = 'Stop'
`$cert = [Security.Cryptography.X509Certificates.X509Certificate2]::new([Convert]::FromBase64String('$data'))
`$store = [Security.Cryptography.X509Certificates.X509Store]::new('TrustedPeople', 'LocalMachine')
`$store.Open('ReadWrite')
try { `$store.Add(`$cert) } finally { `$store.Close() }
"@
    $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($code))
    $process = Start-Process "$PSHOME\powershell.exe" -Verb RunAs -Wait -PassThru `
        -ArgumentList "-NoProfile -NonInteractive -EncodedCommand $encoded"
    if ($process.ExitCode -ne 0 -or !(Test-Path "Cert:\LocalMachine\TrustedPeople\$TrustedThumbprint")) {
        throw '本机证书安装失败'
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

function Register-Signed {
    if (-not (Test-Path $msix)) {
        Write-Log "缺少 MSIX $msix"
        return $false
    }
    try {
        Add-AppxPackage -Path $msix -ExternalLocation $AppDir -ErrorAction Stop
        return $true
    } catch {
        Write-Log "MSIX 注册失败：$($_.Exception.Message)"
        if (!$TrustedThumbprint -or $_.Exception.Message -notmatch '800B0109') { return $false }
    }
    try {
        Install-Certificate
        Add-AppxPackage -Path $msix -ExternalLocation $AppDir -ErrorAction Stop
        return $true
    } catch {
        Write-Log "证书安装或重新注册失败：$($_.Exception.Message)"
        return $false
    }
}

function Test-Commands {
    $iid = [guid]'A08CE4D0-FA25-44AB-B57C-C7B1C323E0B9'
    foreach ($n in 1..5) {
        $id = [guid]"4F3C1D2E-8A6B-4C71-9E52-1B7D3A4C5E0$n"
        $obj = [Activator]::CreateInstance([type]::GetTypeFromCLSID($id))
        $unk = [Runtime.InteropServices.Marshal]::GetIUnknownForObject($obj)
        $ptr = [IntPtr]::Zero
        try {
            $hr = [Runtime.InteropServices.Marshal]::QueryInterface($unk, [ref]$iid, [ref]$ptr)
            [Runtime.InteropServices.Marshal]::ThrowExceptionForHR($hr)
        } finally {
            if ($ptr -ne [IntPtr]::Zero) { [void][Runtime.InteropServices.Marshal]::Release($ptr) }
            [void][Runtime.InteropServices.Marshal]::Release($unk)
        }
    }
}

$registered = (Register-Signed) -or (Register-Loose)
$package = Get-ShellPackage
if ($registered -and $package -and $package.Status -eq 'Ok') {
    try {
        Test-Commands
    } catch {
        Write-Log "菜单接口验证失败：$($_.Exception.Message)"
        exit 1
    }
    Write-Log "注册完成：$($package.PackageFullName) 位置 $($package.InstallLocation)"
    New-ItemProperty -Path $shellKey -Name 'Win11Menu' -Value 1 -PropertyType DWord -Force |
        Out-Null
    exit 0
}

Write-Log '新版右键菜单注册失败，保留旧版菜单'
exit 1
