# 崩溃取证：dmp 清单 + 事件日志 + WER 报告
$ErrorActionPreference = 'Continue'
$o = New-Object System.Collections.Generic.List[string]
function Add($s) { $o.Add([string]$s) }

Add "=== NOW ==="
Add (Get-Date -Format 'yyyy-MM-dd HH:mm:ss')

Add ""
Add "=== CRASH DUMPS ==="
Get-ChildItem "$env:LOCALAPPDATA\CrashDumps\JSSpace.exe.*.dmp" -ErrorAction SilentlyContinue |
  Sort-Object LastWriteTime |
  ForEach-Object { Add ("{0}  {1:N0} B  {2}" -f $_.Name, $_.Length, $_.LastWriteTime.ToString('MM-dd HH:mm:ss')) }

Add ""
Add "=== INSTALL ==="
Get-ChildItem 'C:\Program Files\JSSpace\*.exe' -ErrorAction SilentlyContinue |
  ForEach-Object { Add ("{0}  ver={1}  {2}" -f $_.Name, $_.VersionInfo.FileVersion, $_.LastWriteTime) }
Get-Item 'C:\Program Files\JSSpace\Qt6WebEngineCore.dll' -ErrorAction SilentlyContinue |
  ForEach-Object { Add ("Qt6WebEngineCore.dll {0}  {1}" -f $_.VersionInfo.FileVersion, $_.LastWriteTime) }
Get-ChildItem 'C:\Program Files\JSSpace\qt.conf' -ErrorAction SilentlyContinue |
  ForEach-Object { Add ("qt.conf: " + (Get-Content $_.FullName -Raw)) }

Add ""
Add "=== APPLICATION ERROR EVENTS (JSSpace) ==="
try {
  Get-WinEvent -FilterHashtable @{LogName='Application'; StartTime=(Get-Date).AddDays(-6)} -ErrorAction Stop |
    Where-Object { $_.Message -match 'JSSpace' } |
    Select-Object -First 25 |
    ForEach-Object {
      Add ("--- {0} [#{1}] {2}" -f $_.TimeCreated.ToString('MM-dd HH:mm:ss'), $_.Id, $_.ProviderName)
      Add (($_.Message -replace "`r?`n", ' '))
    }
} catch { Add ("eventlog error: " + $_.Exception.Message) }

Add ""
Add "=== WER REPORTS ==="
$wer = @("$env:ProgramData\Microsoft\Windows\WER\ReportArchive",
         "$env:ProgramData\Microsoft\Windows\WER\ReportQueue",
         "$env:LOCALAPPDATA\Microsoft\Windows\WER\ReportArchive")
foreach ($d in $wer) {
  if (!(Test-Path $d)) { continue }
  Get-ChildItem $d -Directory -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match 'JSSpace' } |
    Sort-Object LastWriteTime -Descending |
    Select-Object -First 4 |
    ForEach-Object {
      Add ("--- WER: " + $_.FullName + "  " + $_.LastWriteTime)
      $f = Join-Path $_.FullName 'Report.wer'
      if (Test-Path $f) {
        Get-Content $f -Encoding Unicode -ErrorAction SilentlyContinue |
          Where-Object { $_ -match '^(Sig\[|DynamicSig\[|Response\.|AppPath|ReportIdentifier|EventType)' } |
          Select-Object -First 40 | ForEach-Object { Add ('   ' + $_) }
      }
    }
}

Add ""
Add "=== AUTOSTART REG ==="
try {
  $k = Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -ErrorAction Stop
  $k.PSObject.Properties | Where-Object { $_.Name -notlike 'PS*' } | ForEach-Object { Add ("{0} = {1}" -f $_.Name, $_.Value) }
} catch { Add 'run key: none' }

Add ""
Add "=== RECENT DOWNLOADS (hta/exe) ==="
Get-ChildItem "$env:USERPROFILE\Downloads" -ErrorAction SilentlyContinue |
  Where-Object { $_.LastWriteTime -gt (Get-Date).AddDays(-6) } |
  Sort-Object LastWriteTime -Descending | Select-Object -First 20 |
  ForEach-Object { Add ("{0}  {1:N0} B  {2}" -f $_.Name, $_.Length, $_.LastWriteTime.ToString('MM-dd HH:mm')) }

$o -join "`r`n" | Out-File -FilePath "$PSScriptRoot\out.txt" -Encoding utf8
