$ErrorActionPreference = 'Continue'
$exe = 'C:\Program Files\JSSpace\JSSpace.exe'
$before = (Get-Date)

function Try-Run($name, [string[]]$argv, [int]$sec = 14) {
  try { $p = Start-Process -FilePath $exe -ArgumentList $argv -PassThru -ErrorAction Stop } catch { "RESULT $name : START-FAIL $($_.Exception.Message)"; return }
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while (-not $p.HasExited -and $sw.Elapsed.TotalSeconds -lt $sec) { Start-Sleep -Milliseconds 300 }
  if ($p.HasExited) { "RESULT {0,-16} : EXITED code={1} {2:N1}s" -f $name, $p.ExitCode, $sw.Elapsed.TotalSeconds }
  else { "RESULT {0,-16} : ALIVE {1:N1}s (killed)" -f $name, $sw.Elapsed.TotalSeconds; try { $p.Kill() } catch {} }
  Start-Sleep -Seconds 1
}

Try-Run 'dead-proxy'   @('--proxy-server=127.0.0.1:9') 14
Try-Run 'blackhole-dns' @('--host-resolver-rules=MAP * 127.0.0.1:9') 14

"== crash events since start =="
$ev = Get-WinEvent -FilterHashtable @{LogName = 'Application'; StartTime = $before; Id = 1000 } -ErrorAction SilentlyContinue |
      Where-Object { $_.Message -match 'JSSpace' }
if (-not $ev) { "  none" } else {
  $ev | ForEach-Object {
    $m = $_.Message -replace "[\r\n]+", ' '
    $off = '?'; if ($m -match '(0x[0-9a-fA-F]{12,16})') { $off = $matches[1] }
    "{0:HH:mm:ss} off={1}" -f $_.TimeCreated, $off
  }
}

"== homepage body =="
$tmp = Join-Path $env:TEMP 'home.html'
& curl.exe -k -sS -m 12 -o $tmp 'https://jsspace.xyz:8443/' 2>&1 | Out-Null
if (Test-Path $tmp) {
  $h = Get-Content $tmp -Raw -Encoding UTF8
  "  len=$($h.Length)"
  foreach ($kw in @('<video', '<audio', 'cefQuery', 'window.open', 'jsSpace', 'external', 'download', 'autoplay', '<iframe', 'bridge', 'chrome.webview')) {
    $c = ([regex]::Matches($h, [regex]::Escape($kw))).Count
    if ($c -gt 0) { "  hit {0,-16} x{1}" -f $kw, $c }
  }
  "  --- scripts ---"
  [regex]::Matches($h, '<script[^>]*src="([^"]+)"') | ForEach-Object { "    " + $_.Groups[1].Value }
}
