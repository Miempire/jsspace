# Verify the whole chain on the server itself:
#   xray client(10888) -> jsl client(15616) -> jsl server(5616) -> xray server(5617) -> internet
# Run as Administrator:
#   powershell -ExecutionPolicy Bypass -File .\verify-server.ps1
param(
    [string]$InstallDir = '',
    [string]$ClientDir  = '',
    [string]$Proxy      = '127.0.0.1:5616'
)

if (-not $InstallDir) { $InstallDir = $PSScriptRoot }
if (-not $ClientDir)  { $ClientDir  = $PSScriptRoot }

$ErrorActionPreference = 'Continue'
$jsl  = Join-Path $InstallDir 'jsl.exe'
$xray = Join-Path $InstallDir 'xray\xray.exe'
$conf = Join-Path $ClientDir 'jsl-client.conf'
$xcfg = Join-Path $ClientDir 'xray-client.json'

foreach ($f in @($jsl, $xray, $conf, $xcfg)) {
    if (-not (Test-Path $f)) { Write-Host "[x] missing: $f" -ForegroundColor Red; exit 1 }
}

Write-Host "== 1) tunnel service listening =="
$tcp = Get-NetTCPConnection -LocalPort 5616 -State Listen -ErrorAction SilentlyContinue
$udp = Get-NetUDPEndpoint  -LocalPort 5616 -ErrorAction SilentlyContinue
Write-Host ("   TCP 5616 : " + $(if ($tcp) { 'LISTEN' } else { 'MISSING' }))
Write-Host ("   UDP 5616 : " + $(if ($udp) { 'BOUND'  } else { 'MISSING' }))

Write-Host "== 2) xray inbounds (5617 / 5620) =="
$x1 = Get-NetTCPConnection -LocalPort 5617 -State Listen -ErrorAction SilentlyContinue
$x2 = Get-NetUDPEndpoint  -LocalPort 5620 -ErrorAction SilentlyContinue
Write-Host ("   TCP 5617 : " + $(if ($x1) { 'LISTEN' } else { 'MISSING -> run xray\run-xray.cmd' }))
Write-Host ("   UDP 5620 : " + $(if ($x2) { 'BOUND'  } else { 'MISSING -> run xray\run-xray.cmd' }))

# loopback test: no NAT hairpin needed
$tmpConf = Join-Path $env:TEMP 'jsl-client-verify.conf'
$text = [IO.File]::ReadAllText($conf, [Text.Encoding]::UTF8)
$text = [regex]::Replace($text, '(?m)^\s*server\s*=.*$', "server=$Proxy")
[IO.File]::WriteAllText($tmpConf, $text, [Text.UTF8Encoding]::new($false))

Write-Host "== 3) start jsl client + xray client =="
$p1 = Start-Process -FilePath $jsl -ArgumentList ('client --config "' + $tmpConf + '"') -PassThru -WindowStyle Hidden
$xlog = Join-Path $env:TEMP 'xray-verify.log'
$p2 = Start-Process -FilePath $xray -ArgumentList ('run -c "' + $xcfg + '"') -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput $xlog -RedirectStandardError "$xlog.err"
Start-Sleep -Seconds 4

Write-Host "== 4) fetch https://example.com/ through the tunnel =="
$r = & curl.exe -sS -m 25 --socks5-hostname 127.0.0.1:10888 'https://example.com/' 2>&1
$flat = ($r -join ' ') -replace '\s+', ' '
$pass = ($flat -match 'Example Domain')

Write-Host "== 5) cleanup =="
foreach ($p in @($p1, $p2)) { try { if ($p -and -not $p.HasExited) { $p.Kill() } } catch {} }
Remove-Item $tmpConf -Force -ErrorAction SilentlyContinue

if ($pass) {
    Write-Host ""
    Write-Host "  PASS  tunnel works: jsl client -> jsl server -> xray -> internet" -ForegroundColor Green
    Write-Host "  client settings:  server = <public ip:39520>   psk = <see jsl.conf>"
    exit 0
}

Write-Host ""
Write-Host "  FAIL  no content returned. details:" -ForegroundColor Red
if ($flat.Length -gt 0) { Write-Host ("   " + $flat.Substring(0, [Math]::Min(300, $flat.Length))) }
Write-Host "--- xray stderr ---"
if (Test-Path "$xlog.err") { Get-Content "$xlog.err" -Tail 15 }
Write-Host "--- jsl.log ---"
$svcLog = Join-Path $InstallDir 'jsl.log'
if (Test-Path $svcLog) { Get-Content $svcLog -Tail 15 }
exit 1
