$ErrorActionPreference = 'Continue'
"== JSSpace crashes by day (last 30d) =="
Get-WinEvent -FilterHashtable @{LogName = 'Application'; Id = 1000; StartTime = (Get-Date).AddDays(-30) } -ErrorAction SilentlyContinue |
  Where-Object { $_.Message -match 'JSSpace' } |
  ForEach-Object {
    $m = $_.Message -replace "[\r\n]+", ' '
    $ver = '?'; $mod = '?'; $off = '?'
    if ($m -match '([0-9]+\.[0-9]+\.[0-9]+\.[0-9]+)') { $ver = $matches[1] }
    if ($m -match '(libcef\.dll|JSSpace\.exe|chrome_elf\.dll|mdk\.dll)') { $mod = $matches[1] }
    if ($m -match '(0x[0-9a-fA-F]{12,16})\s*Faulting|(0x[0-9a-fA-F]{12,16})') { }
    [pscustomobject]@{ t = $_.TimeCreated; ver = $ver; mod = $mod }
  } |
  Group-Object { $_.t.ToString('yyyy-MM-dd') } |
  ForEach-Object {
    $vers = ($_.Group | ForEach-Object { $_.ver } | Select-Object -Unique) -join ','
    $mods = ($_.Group | ForEach-Object { $_.mod } | Select-Object -Unique) -join ','
    "{0}  count={1,3}  ver={2}  mod={3}" -f $_.Name, $_.Count, $vers, $mods
  }

"== hotfixes (last 12) =="
Get-HotFix -ErrorAction SilentlyContinue | Sort-Object InstalledOn -Descending | Select-Object -First 12 |
  ForEach-Object { "{0:yyyy-MM-dd}  {1}  {2}" -f $_.InstalledOn, $_.HotFixID, $_.Description }

"== programs installed 2026-12-04..now =="
$keys = @('HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*','HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*','HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*')
Get-ItemProperty $keys -ErrorAction SilentlyContinue |
  Where-Object { $_.InstallDate -and $_.InstallDate -ge '20261204' } |
  Sort-Object InstallDate -Descending |
  ForEach-Object { "{0}  {1}  {2}" -f $_.InstallDate, $_.DisplayName, $_.DisplayVersion }

"== JSSpace install/uninstall traces =="
Get-ChildItem 'C:\Program Files\JSSpace' -Filter 'unins*' | ForEach-Object { "{0}  {1}" -f $_.LastWriteTime, $_.Name }
Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*' -ErrorAction SilentlyContinue |
  Where-Object { $_.DisplayName -match 'JSSpace|静水' } |
  ForEach-Object { "uninstall: {0}  ver={1}  date={2}  loc={3}" -f $_.DisplayName, $_.DisplayVersion, $_.InstallDate, $_.InstallLocation }
