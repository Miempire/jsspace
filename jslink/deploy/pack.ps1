$ErrorActionPreference = 'Continue'
$jsl  = 'E:\client for jsspace\jslink'
$dist = Join-Path $jsl 'dist\jsl-server-win-x64'
if (Test-Path $dist) { Remove-Item $dist -Recurse -Force }
New-Item -ItemType Directory -Force $dist | Out-Null
New-Item -ItemType Directory -Force (Join-Path $dist 'xray') | Out-Null

Copy-Item (Join-Path $jsl 'out\win-sc\jsl.exe')                   $dist -Force
Copy-Item (Join-Path $jsl 'deploy\windows\jsl.conf')              $dist -Force
Copy-Item (Join-Path $jsl 'deploy\windows\install-service.ps1')   $dist -Force
Copy-Item (Join-Path $jsl 'deploy\windows\uninstall-service.ps1') $dist -Force
Copy-Item (Join-Path $jsl 'deploy\windows\install.cmd')           $dist -Force
Copy-Item (Join-Path $jsl 'deploy\windows\uninstall.cmd')         $dist -Force

$xsrc = 'E:\client for jsspace\XrayCores\Xray-windows-64'
Copy-Item (Join-Path $xsrc 'xray.exe')    (Join-Path $dist 'xray') -Force
Copy-Item (Join-Path $xsrc 'geoip.dat')   (Join-Path $dist 'xray') -Force
Copy-Item (Join-Path $xsrc 'geosite.dat') (Join-Path $dist 'xray') -Force
Copy-Item (Join-Path $jsl 'configs\xray-server.json') (Join-Path $dist 'xray') -Force
Copy-Item (Join-Path $jsl 'deploy\windows\xray\run-xray.cmd') (Join-Path $dist 'xray') -Force

# xray launcher (ASCII only)
$runXray = @'
# Start Xray in the background (no window). Skip if Xray is already running.
$exe = Join-Path $PSScriptRoot 'xray.exe'
$cfg = Join-Path $PSScriptRoot 'xray-server.json'
Start-Process -FilePath $exe -ArgumentList @('run','-c',$cfg) -WindowStyle Hidden
Write-Host "xray started (VLESS tcp 127.0.0.1:5617, mKCP udp 127.0.0.1:5620)"
'@
[IO.File]::WriteAllText((Join-Path $dist 'xray\run-xray.ps1'), $runXray, [Text.UTF8Encoding]::new($true))

# README: read as UTF-8 explicitly, write back as UTF-8 with BOM (Notepad-friendly)
$srcTxt = Join-Path $jsl 'deploy\README-server.txt'
$txt = [IO.File]::ReadAllText($srcTxt, [Text.Encoding]::UTF8)
[IO.File]::WriteAllText((Join-Path $dist 'README.txt'), $txt, [Text.UTF8Encoding]::new($true))

"== package tree =="
Get-ChildItem $dist -Recurse -File | Sort-Object FullName | ForEach-Object {
    "{0,12:N0}  {1}" -f $_.Length, $_.FullName.Replace($dist + '\', '')
}
