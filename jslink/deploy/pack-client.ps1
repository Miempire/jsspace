$ErrorActionPreference = 'Continue'
$jsl = 'E:\client for jsspace\jslink'
$kit = Join-Path $jsl 'dist\jsl-client-win-x64'
if (Test-Path $kit) { Remove-Item $kit -Recurse -Force }
New-Item -ItemType Directory -Force $kit | Out-Null
New-Item -ItemType Directory -Force (Join-Path $kit 'xray') | Out-Null

$c = Join-Path $jsl 'deploy\client'
Copy-Item (Join-Path $jsl 'out\win-sc\jsl.exe')      $kit -Force
Copy-Item (Join-Path $c 'jsl-client.conf')           $kit -Force
Copy-Item (Join-Path $c 'xray-client.json')          $kit -Force
Copy-Item (Join-Path $c 'start.cmd')                 $kit -Force
Copy-Item (Join-Path $c 'stop.cmd')                  $kit -Force
Copy-Item (Join-Path $c 'verify-server.ps1')         $kit -Force

$xs = 'E:\client for jsspace\XrayCores\Xray-windows-64'
Copy-Item (Join-Path $xs 'xray.exe')    (Join-Path $kit 'xray') -Force
Copy-Item (Join-Path $xs 'geoip.dat')   (Join-Path $kit 'xray') -Force
Copy-Item (Join-Path $xs 'geosite.dat') (Join-Path $kit 'xray') -Force

$srcTxt = Join-Path $c 'README.txt'
$txt = [IO.File]::ReadAllText($srcTxt, [Text.Encoding]::UTF8)
[IO.File]::WriteAllText((Join-Path $kit 'README.txt'), $txt, [Text.UTF8Encoding]::new($true))

"== kit tree =="
Get-ChildItem $kit -Recurse -File | Sort-Object FullName | ForEach-Object {
    "{0,12:N0}  {1}" -f $_.Length, $_.FullName.Replace($kit + '\', '')
}
