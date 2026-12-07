$ErrorActionPreference = 'Continue'
$exe = 'C:\Program Files\JSSpace\JSSpace.exe'
$root = "$env:APPDATA\JSSpace"
$bak = "$env:APPDATA\JSSpace.bak_profile"
$before = (Get-Date)

"== full profile reset test =="
if (Test-Path $bak) { Remove-Item $bak -Recurse -Force -ErrorAction SilentlyContinue }
try { Rename-Item $root $bak -Force -ErrorAction Stop; "  profile moved -> $bak" } catch { "  ERR move: $($_.Exception.Message)" }

function Try-Run($name, [int]$sec = 18) {
  try { $p = Start-Process -FilePath $exe -PassThru -ErrorAction Stop } catch { "RESULT $name : START-FAIL $($_.Exception.Message)"; return }
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while (-not $p.HasExited -and $sw.Elapsed.TotalSeconds -lt $sec) { Start-Sleep -Milliseconds 400 }
  if ($p.HasExited) { "RESULT {0} : EXITED code={1} after {2:N1}s" -f $name, $p.ExitCode, $sw.Elapsed.TotalSeconds }
  else { "RESULT {0} : ALIVE {1:N1}s (killed)" -f $name, $sw.Elapsed.TotalSeconds; try { $p.Kill() } catch {} }
  Start-Sleep -Seconds 2
}

Try-Run 'R1_brandnew_profile' 18
Try-Run 'R2_brandnew_profile' 18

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

"== new profile cef.log =="
$log = "$root\JSSpace\cef.log"
if (Test-Path $log) { Get-Content $log -Tail 10 | ForEach-Object { "  $_" } } else { "  (no cef.log)" }

"== restore old profile =="
Get-Process JSSpace -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 1
if (Test-Path $root) { Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue }
if (Test-Path $bak) { try { Rename-Item $bak $root -Force -ErrorAction Stop; "  restored" } catch { "  ERR restore: $($_.Exception.Message)" } }
