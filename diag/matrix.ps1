$ErrorActionPreference = 'Continue'
$exe = 'C:\Program Files\JSSpace\JSSpace.exe'
$before = (Get-Date)

$tests = @(
  @{ n = 'A_baseline';    a = '' },
  @{ n = 'B_disable_gpu'; a = '--disable-gpu' },
  @{ n = 'C_no_sandbox';  a = '--no-sandbox' },
  @{ n = 'D_swiftshader'; a = '--use-angle=swiftshader --disable-gpu-compositing' },
  @{ n = 'E_disable_ext'; a = '--disable-extensions' },
  @{ n = 'F_fresh_prof';  a = '--user-data-dir=C:\Users\ADMIN\AppData\Local\Temp\jsprof_diag' }
)

foreach ($t in $tests) {
  $argv = @()
  if ($t.a) { $argv = @($t.a.Split(' ') | Where-Object { $_ }) }
  try {
    $p = Start-Process -FilePath $exe -ArgumentList $argv -PassThru -ErrorAction Stop
  } catch {
    "RESULT {0,-14} : START-FAIL {1}" -f $t.n, $_.Exception.Message
    continue
  }
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while (-not $p.HasExited -and $sw.Elapsed.TotalSeconds -lt 14) { Start-Sleep -Milliseconds 400 }
  if ($p.HasExited) {
    "RESULT {0,-14} : EXITED code={1} after {2:N1}s" -f $t.n, $p.ExitCode, $sw.Elapsed.TotalSeconds
  } else {
    "RESULT {0,-14} : ALIVE {1:N1}s (killed)" -f $t.n, $sw.Elapsed.TotalSeconds
    try { $p.Kill() } catch {}
  }
  Start-Sleep -Seconds 1
}

"== new crash events since start =="
Get-WinEvent -FilterHashtable @{LogName = 'Application'; StartTime = $before; Id = 1000 } -ErrorAction SilentlyContinue |
  Where-Object { $_.Message -match 'JSSpace' } |
  ForEach-Object {
    $m = $_.Message -replace "`r?`n", ' '
    $dll = [regex]::Matches($m, '[A-Za-z0-9_.]+\.dll') | ForEach-Object { $_.Value } | Select-Object -Unique
    $hex = [regex]::Matches($m, '0x[0-9a-fA-F]{4,16}') | ForEach-Object { $_.Value } | Select-Object -Unique
    "{0:HH:mm:ss} dll={1} hex={2}" -f $_.TimeCreated, ($dll -join ','), ($hex -join ',')
  }
