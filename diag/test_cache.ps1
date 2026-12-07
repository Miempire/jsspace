$ErrorActionPreference = 'Continue'
$exe = 'C:\Program Files\JSSpace\JSSpace.exe'
$root = "$env:APPDATA\JSSpace"
$log = "$root\JSSpace\cef.log"
$before = (Get-Date)

"== cache dirs =="
$cands = Get-ChildItem $root -Recurse -Directory -ErrorAction SilentlyContinue |
  Where-Object { $_.Name -in @('Cache', 'Code Cache', 'GPUCache', 'DawnCache', 'GrShaderCache', 'ShaderCache', 'GPUPersistentCache', 'Service Worker') }
foreach ($c in $cands) {
  $sz = (Get-ChildItem $c.FullName -Recurse -File -ErrorAction SilentlyContinue | Measure-Object Length -Sum).Sum
  "{0,12:N0}  {1}" -f $sz, $c.FullName
}

"== rename caches =="
foreach ($c in $cands) {
  $new = $c.FullName + '.bak_diag'
  if (Test-Path $new) { Remove-Item $new -Recurse -Force -ErrorAction SilentlyContinue }
  try { Rename-Item $c.FullName $new -Force -ErrorAction Stop; "  ok  $($c.FullName)" } catch { "  ERR $($c.FullName) : $($_.Exception.Message)" }
}

function Try-Run($name, $argv, [int]$sec = 16) {
  try { $p = Start-Process -FilePath $exe -ArgumentList $argv -PassThru -ErrorAction Stop } catch { "RESULT $name : START-FAIL $($_.Exception.Message)"; return }
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while (-not $p.HasExited -and $sw.Elapsed.TotalSeconds -lt $sec) { Start-Sleep -Milliseconds 400 }
  if ($p.HasExited) { "RESULT {0} : EXITED code={1} after {2:N1}s" -f $name, $p.ExitCode, $sw.Elapsed.TotalSeconds }
  else { "RESULT {0} : ALIVE {1:N1}s (killed)" -f $name, $sw.Elapsed.TotalSeconds; try { $p.Kill() } catch {} }
  Start-Sleep -Seconds 1
}

Try-Run 'C1_cache_cleared' @() 16
Try-Run 'C2_cache_cleared' @('--enable-logging', '--v=1') 16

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

"== cef.log (size + tail) =="
if (Test-Path $log) {
  "  size = {0:N0}" -f (Get-Item $log).Length
  Get-Content $log -Tail 15 | ForEach-Object { "  $_" }
}
