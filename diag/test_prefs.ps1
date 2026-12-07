$ErrorActionPreference = 'Continue'
$exe = 'C:\Program Files\JSSpace\JSSpace.exe'
$root = "$env:APPDATA\JSSpace\JSSpace"
$before = (Get-Date)

"== app config files =="
Get-ChildItem $root -Recurse -File -Include *.json -ErrorAction SilentlyContinue |
  Where-Object { $_.FullName -notmatch '\\cache|Cache|storage\\|Default\\|cef\\Default|Extensions' -and $_.Length -lt 20000 } |
  Sort-Object LastWriteTime -Descending | Select-Object -First 12 |
  ForEach-Object {
    "{0,7:N0}  {1:MM-dd HH:mm}  {2}" -f $_.Length, $_.LastWriteTime, $_.FullName
    $t = Get-Content $_.FullName -Raw -ErrorAction SilentlyContinue
    if ($t) { $f = $t -replace "[\r\n]+", ' '; "        " + $f.Substring(0, [Math]::Min(300, $f.Length)) }
  }

"== move prefs away =="
$targets = @(
  "$root\cef\Local State",
  "$root\cef\Default\Preferences",
  "$root\cef\Default\Secure Preferences",
  "$root\Local State",
  "$root\Default\Preferences"
)
foreach ($t in $targets) {
  if (Test-Path $t) {
    $n = $t + '.bak_diag'
    if (Test-Path $n) { Remove-Item $n -Force -ErrorAction SilentlyContinue }
    try { Rename-Item $t $n -Force -ErrorAction Stop; "  ok  $t" } catch { "  ERR $t : $($_.Exception.Message)" }
  } else { "  --  $t (absent)" }
}

$empty = New-Object System.Collections.ArrayList
function Try-Run($name, [int]$sec = 16) {
  try { $p = Start-Process -FilePath $exe -PassThru -ErrorAction Stop } catch { "RESULT $name : START-FAIL $($_.Exception.Message)"; return }
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while (-not $p.HasExited -and $sw.Elapsed.TotalSeconds -lt $sec) { Start-Sleep -Milliseconds 400 }
  if ($p.HasExited) { "RESULT {0} : EXITED code={1} after {2:N1}s" -f $name, $p.ExitCode, $sw.Elapsed.TotalSeconds }
  else { "RESULT {0} : ALIVE {1:N1}s (killed)" -f $name, $sw.Elapsed.TotalSeconds; try { $p.Kill() } catch {} }
  Start-Sleep -Seconds 1
}

Try-Run 'P1_prefs_reset' 16
Try-Run 'P2_prefs_reset' 16

"== crash events since start =="
$ev = Get-WinEvent -FilterHashtable @{LogName = 'Application'; StartTime = $before; Id = 1000 } -ErrorAction SilentlyContinue |
      Where-Object { $_.Message -match 'JSSpace' }
if (-not $ev) { "  none" } else {
  $ev | ForEach-Object {
    $m = $_.Message -replace "[\r\n]+", ' '
    $hex = [regex]::Matches($m, '0x[0-9a-fA-F]{4,16}') | ForEach-Object { $_.Value } | Select-Object -Unique
    "{0:HH:mm:ss} {1}" -f $_.TimeCreated, ($hex -join ',')
  }
}
