$ErrorActionPreference = 'Continue'
"== all JSSpace app-error events since 12-05, chronological =="
Get-WinEvent -FilterHashtable @{LogName = 'Application'; Id = 1000; StartTime = (Get-Date '2026-12-05 00:00:00') } -ErrorAction SilentlyContinue |
  Where-Object { $_.Message -match 'JSSpace' } |
  Sort-Object TimeCreated |
  ForEach-Object {
    $m = $_.Message -replace "[\r\n]+", ' '
    $ver = '?'; if ($m -match 'JSSpace\.exe[^0-9]*([0-9]+\.[0-9]+\.[0-9]+\.[0-9]+)') { $ver = $matches[1] }
    $off = '?'; if ($m -match '(0x[0-9a-fA-F]{12,16})') { $off = $matches[1] }
    "{0:MM-dd HH:mm:ss}  ver={1,-9} off={2}" -f $_.TimeCreated, $ver, $off
  }

"== first-run / profile activity =="
foreach ($p in @("$env:APPDATA\JSSpace\JSSpace\cef\Last Browser","$env:APPDATA\JSSpace\JSSpace\cef\First Run","$env:APPDATA\JSSpace\JSSpace\cef\Local State")) {
  if (Test-Path $p) { "  {0:MM-dd HH:mm}  {1}" -f (Get-Item $p).LastWriteTime, (Split-Path $p -Leaf) }
}
"== installer download cache / old versions =="
Get-ChildItem "$env:LOCALAPPDATA\Temp" -Filter '*JSSpace*' -ErrorAction SilentlyContinue | Select-Object -First 10 | ForEach-Object { "  {0:MM-dd HH:mm}  {1:N0}  {2}" -f $_.LastWriteTime, $_.Length, $_.Name }
Get-ChildItem "$env:USERPROFILE\Downloads" -Filter '*JSSpace*' -ErrorAction SilentlyContinue | Select-Object -First 10 | ForEach-Object { "  {0:MM-dd HH:mm}  {1:N0}  {2}" -f $_.LastWriteTime, $_.Length, $_.Name }
"== edge / webview2 versions =="
$wv = Get-ItemProperty 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}' -ErrorAction SilentlyContinue
"  webview2: $($wv.pv)"
$ed = Get-ItemProperty 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{56EB18F8-B008-4CBD-B6D2-8C97FE7E9062}' -ErrorAction SilentlyContinue
"  edge    : $($ed.pv)"
