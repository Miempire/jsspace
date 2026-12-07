$ErrorActionPreference = 'Continue'
$exe   = 'C:\Program Files\JSSpace\JSSpace.exe'
$crx   = 'C:\Users\ADMIN\AppData\Local\ChromeExtensionCache\xl_ext_chrome.crx'
$before = (Get-Date)

"== crx file =="
if (Test-Path $crx) {
  $f = Get-Item $crx
  "  {0}  size={1:N0}  mtime={2:MM-dd HH:mm}" -f $f.Name, $f.Length, $f.LastWriteTime
  $fs = [IO.File]::OpenRead($crx); $h = New-Object byte[] 16; [void]$fs.Read($h,0,16); $fs.Close()
  "  head: {0}" -f (($h | ForEach-Object { '{0:X2}' -f $_ }) -join ' ')
} else { "  absent" }

"== rename crx away =="
if (Test-Path $crx) { Rename-Item $crx 'xl_ext_chrome.crx.bak' -Force; "  renamed -> .bak" }

function Try-Run($name, [int]$sec = 15) {
  try { $p = Start-Process -FilePath $exe -PassThru -ErrorAction Stop } catch { "RESULT $name : START-FAIL $($_.Exception.Message)"; return }
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while (-not $p.HasExited -and $sw.Elapsed.TotalSeconds -lt $sec) { Start-Sleep -Milliseconds 400 }
  if ($p.HasExited) { "RESULT {0} : EXITED code={1} after {2:N1}s" -f $name, $p.ExitCode, $sw.Elapsed.TotalSeconds }
  else { "RESULT {0} : ALIVE {1:N1}s (killed)" -f $name, $sw.Elapsed.TotalSeconds; try { $p.Kill() } catch {} }
  Start-Sleep -Seconds 1
}

Try-Run 'T1_no_crx' 15
Try-Run 'T2_no_crx' 15

"== crash events since start =="
$ev = Get-WinEvent -FilterHashtable @{LogName = 'Application'; StartTime = $before; Id = 1000 } -ErrorAction SilentlyContinue |
      Where-Object { $_.Message -match 'JSSpace' }
if (-not $ev) { "  none" } else {
  $ev | ForEach-Object {
    $m = $_.Message -replace "`r?`n", ' '
    $hex = [regex]::Matches($m, '0x[0-9a-fA-F]{4,16}') | ForEach-Object { $_.Value } | Select-Object -Unique
    "{0:HH:mm:ss} {1}" -f $_.TimeCreated, ($hex -join ',')
  }
}

"== cef.log tail =="
$log = "$env:APPDATA\JSSpace\JSSpace\cef.log"
if (Test-Path $log) { Get-Content $log -Tail 12 | ForEach-Object { "  $_" } }
