$ErrorActionPreference = 'Continue'
$exe = 'C:\Program Files\JSSpace\JSSpace.exe'
$before = (Get-Date)

function Try-Run($name, [string[]]$argv, [int]$sec = 14) {
  if (-not $argv -or $argv.Count -eq 0) { $argv = @('--noop') }
  try { $p = Start-Process -FilePath $exe -ArgumentList $argv -PassThru -ErrorAction Stop } catch { "RESULT $name : START-FAIL $($_.Exception.Message)"; return }
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while (-not $p.HasExited -and $sw.Elapsed.TotalSeconds -lt $sec) { Start-Sleep -Milliseconds 300 }
  if ($p.HasExited) { "RESULT {0,-34} : EXITED code={1} {2:N1}s" -f $name, $p.ExitCode, $sw.Elapsed.TotalSeconds }
  else { "RESULT {0,-34} : ALIVE {1:N1}s (killed)" -f $name, $sw.Elapsed.TotalSeconds; try { $p.Kill() } catch {} }
  Start-Sleep -Seconds 1
}

Try-Run 'no-medikeys'        @('--disable-features=HardwareMediaKeyHandling') 14
Try-Run 'no-mediasession'    @('--disable-features=HardwareMediaKeyHandling,MediaSessionService') 14
Try-Run 'no-audio-service'   @('--disable-features=AudioServiceOutOfProcess', '--disable-audio-output') 14
Try-Run 'no-protocol-handler' @('--disable-features=WinrtShareDataTransfer,DesktopPWAsRunOnOsLogin') 14

"== crash events since start =="
$ev = Get-WinEvent -FilterHashtable @{LogName = 'Application'; StartTime = $before; Id = 1000 } -ErrorAction SilentlyContinue |
      Where-Object { $_.Message -match 'JSSpace' }
"  count=" + @($ev).Count
