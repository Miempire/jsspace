# Install jsl.exe as a Windows service (JSL tunnel on 5616 TCP+UDP).
#   powershell -ExecutionPolicy Bypass -File install-service.ps1
#   or just double-click install.cmd
param(
    [string]$InstallDir = 'C:\jsl',
    [string]$ServiceName = 'JSL',
    [int]$Port = 5616,
    [switch]$SkipFirewall
)

$ErrorActionPreference = 'Stop'

function Assert-Admin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $p = New-Object Security.Principal.WindowsPrincipal($id)
    if (-not $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw "Needs elevated PowerShell (Run as Administrator)."
    }
}

# 停掉旧服务 + 杀掉还占着 jsl.exe 的进程（服务卡在 START_PENDING 时 Stop-Service 会失效）
function Stop-Existing {
    param([string]$Name, [string]$Dir)

    $svc = Get-Service -Name $Name -ErrorAction SilentlyContinue
    if ($svc) {
        Write-Host "Stopping existing service $Name ..."
        try { Stop-Service -Name $Name -Force -ErrorAction SilentlyContinue } catch {}
        $deadline = (Get-Date).AddSeconds(15)
        while ((Get-Date) -lt $deadline) {
            $s = Get-Service -Name $Name -ErrorAction SilentlyContinue
            if ($null -eq $s) { break }
            if ($s.Status -eq 'Stopped') { break }
            Start-Sleep -Milliseconds 500
        }
        sc.exe delete $Name | Out-Null
        Start-Sleep -Seconds 1
    }

    $all = Get-CimInstance Win32_Process -Filter "Name='jsl.exe'" -ErrorAction SilentlyContinue
    $targets = $all | Where-Object {
        ($_.ExecutablePath -and $_.ExecutablePath -like "$Dir*") -or
        ($_.CommandLine -and $_.CommandLine -match 'service\s+--config')
    }
    foreach ($p in $targets) {
        Write-Host "Killing lingering jsl.exe (pid $($p.ProcessId)) ..."
        try { Stop-Process -Id $p.ProcessId -Force -ErrorAction Stop } catch {}
    }
    if ($targets) { Start-Sleep -Milliseconds 1200 }
}

# 文件可能还被系统短暂占用：重试若干次
function Copy-Retry {
    param([string]$From, [string]$To, [int]$Seconds = 20)
    $deadline = (Get-Date).AddSeconds($Seconds)
    $last = $null
    while ($true) {
        try {
            Copy-Item -Path $From -Destination $To -Force -ErrorAction Stop
            return
        } catch {
            $last = $_
            if ((Get-Date) -ge $deadline) {
                throw ("复制失败（文件被占用超过 ${Seconds}s）：`n  {0}`n  → 手工执行: taskkill /f /im jsl.exe  然后重试" -f $last.Exception.Message)
            }
            Start-Sleep -Milliseconds 700
        }
    }
}

Assert-Admin

$here    = Split-Path -Parent $MyInvocation.MyCommand.Path
$srcExe  = Join-Path $here 'jsl.exe'
$srcConf = Join-Path $here 'jsl.conf'
if (-not (Test-Path $srcExe))  { throw "jsl.exe not found next to this script: $srcExe" }
if (-not (Test-Path $srcConf)) { throw "jsl.conf not found next to this script: $srcConf" }

New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
$exe  = Join-Path $InstallDir 'jsl.exe'
$conf = Join-Path $InstallDir 'jsl.conf'
$log  = Join-Path $InstallDir 'jsl.log'

# 关键：先停服务、再杀进程，最后才碰文件
Stop-Existing -Name $ServiceName -Dir $InstallDir

Copy-Retry $srcExe $exe
Copy-Retry $srcConf $conf
Write-Host "Installed to $InstallDir"

# ---- PSK: read as UTF-8, generate one if the file has none -------------------
$utf8 = New-Object System.Text.UTF8Encoding($false)
$text = [IO.File]::ReadAllText($conf, [Text.Encoding]::UTF8)
if ($text -notmatch '(?m)^\s*psk\s*=\s*[0-9a-fA-F]{64}\s*$') {
    $newPsk = (& $exe genpsk).Trim()
    if ($text -match '(?m)^\s*psk\s*=.*$') {
        $text = [regex]::Replace($text, '(?m)^\s*psk\s*=.*$', "psk=$newPsk")
    } else {
        $text = $text.TrimEnd() + "`r`npsk=$newPsk`r`n"
    }
    [IO.File]::WriteAllText($conf, $text, $utf8)
    Write-Host ""
    Write-Host "PSK generated and written to jsl.conf:" -ForegroundColor Yellow
    Write-Host "  $newPsk" -ForegroundColor Yellow
    Write-Host "  (paste the same value into every client)" -ForegroundColor Yellow
    Write-Host ""
}

# ---- create the service ------------------------------------------------------
$binPath = '"' + $exe + '" service --config "' + $conf + '" --log "' + $log + '"'
New-Service -Name $ServiceName -BinaryPathName $binPath -DisplayName 'JSLink Tunnel' `
            -Description 'Private-protocol tunnel (JSL v1) in front of Xray on 5616/TCP+UDP' `
            -StartupType Automatic | Out-Null
Write-Host "Service created: $ServiceName"

sc.exe failure $ServiceName reset= 86400 actions= restart/5000/restart/5000/restart/5000 | Out-Null

if (-not $SkipFirewall) {
    foreach ($proto in 'TCP', 'UDP') {
        $rname = "JSL $Port $proto"
        Remove-NetFirewallRule -DisplayName $rname -ErrorAction SilentlyContinue
        New-NetFirewallRule -DisplayName $rname -Direction Inbound -Action Allow `
            -Protocol $proto -LocalPort $Port -Profile Any | Out-Null
        Write-Host "Firewall rule added: $rname"
    }
}

# ---- start with a hard timeout, dump diagnostics on failure ------------------
$ok = $true
try {
    Start-Service -Name $ServiceName -ErrorAction Stop
    (Get-Service -Name $ServiceName).WaitForStatus('Running', [TimeSpan]::FromSeconds(20))
} catch {
    $ok = $false
    Write-Host ""
    Write-Host "Service failed to start: $($_.Exception.Message)" -ForegroundColor Red
}

if (-not $ok) {
    Write-Host "--- sc qc ---"
    sc.exe qc $ServiceName
    Write-Host "--- jsl.log (tail) ---"
    if (Test-Path $log) { Get-Content $log -Tail 30 } else { Write-Host "(no log yet)" }
    Write-Host "--- Application event log ---"
    Get-WinEvent -FilterHashtable @{ LogName = 'Application'; StartTime = (Get-Date).AddMinutes(-10) } -ErrorAction SilentlyContinue |
        Where-Object { $_.Message -match 'jsl|JSL' } | Select-Object -First 5 |
        ForEach-Object { Write-Host $_.Message }
    Write-Host ""
    Write-Host "Tip: run it in the foreground to see the real error:" -ForegroundColor Yellow
    Write-Host "     & '$exe' server --config '$conf'" -ForegroundColor Yellow
    exit 1
}

$svc = Get-Service -Name $ServiceName
Write-Host ""
Write-Host "Service status: $($svc.Status)" -ForegroundColor Green
Write-Host "Listening:"
Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue |
    ForEach-Object { Write-Host ("  TCP " + $_.LocalAddress + ":" + $_.LocalPort) }
Get-NetUDPEndpoint -LocalPort $Port -ErrorAction SilentlyContinue |
    ForEach-Object { Write-Host ("  UDP " + $_.LocalAddress + ":" + $_.LocalPort) }
Write-Host ""
Write-Host "Log:    $log"
Write-Host "Stop:   Stop-Service $ServiceName"
Write-Host "Remove: powershell -ExecutionPolicy Bypass -File uninstall-service.ps1"
