$ErrorActionPreference = 'Continue'
$exe = 'C:\Program Files\JSSpace\JSSpace.exe'
$root = "$env:APPDATA\JSSpace\JSSpace"
$before = (Get-Date)
$errLog = 'E:\client for jsspace\diag\stderr.log'
if (Test-Path $errLog) { Remove-Item $errLog -Force }

function Try-Run($name, [string[]]$argv, [hashtable]$envs, [int]$sec = 14) {
  $old = @{}
  if ($envs) { foreach ($k in $envs.Keys) { $old[$k] = [Environment]::GetEnvironmentVariable($k, 'Process'); [Environment]::SetEnvironmentVariable($k, $envs[$k], 'Process') } }
  try {
    $p = Start-Process -FilePath $exe -ArgumentList $argv -PassThru -ErrorAction Stop `
         -RedirectStandardError $errLog -RedirectStandardOutput "$errLog.out"
  } catch { "RESULT $name : START-FAIL $($_.Exception.Message)"; return }
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while (-not $p.HasExited -and $sw.Elapsed.TotalSeconds -lt $sec) { Start-Sleep -Milliseconds 300 }
  if ($p.HasExited) { "RESULT {0,-16} : EXITED code={1} {2:N1}s" -f $name, $p.ExitCode, $sw.Elapsed.TotalSeconds }
  else { "RESULT {0,-16} : ALIVE {1:N1}s (killed)" -f $name, $sw.Elapsed.TotalSeconds; try { $p.Kill() } catch {} }
  Start-Sleep -Seconds 1
  if ($envs) { foreach ($k in $old.Keys) { [Environment]::SetEnvironmentVariable($k, $old[$k], 'Process') } }
}

"== DPI experiments =="
Try-Run 'dpi_qt1'   @() @{ QT_SCALE_FACTOR = '1'; QT_ENABLE_HIGHDPI_SCALING = '0'; QT_AUTO_SCREEN_SCALE_FACTOR = '0' } 14
Try-Run 'dpi_flag1' @('--force-device-scale-factor=1', '--high-dpi-support=1') @{} 14

"== verbose chromium stderr =="
Try-Run 'stderr_v1' @('--enable-logging=stderr', '--v=1') @{} 12
if (Test-Path $errLog) {
  $lines = Get-Content $errLog -ErrorAction SilentlyContinue
  "  stderr lines: $($lines.Count)"
  ($lines | Select-Object -Last 25) | ForEach-Object { "    $_" }
}

"== crash events since start =="
$ev = Get-WinEvent -FilterHashtable @{LogName = 'Application'; StartTime = $before; Id = 1000 } -ErrorAction SilentlyContinue |
      Where-Object { $_.Message -match 'JSSpace' }
if (-not $ev) { "  none" } else { "  count=" + @($ev).Count }

"== restore renamed artifacts =="
$pairs = @(
  @{ b = 'C:\Users\ADMIN\AppData\Local\ChromeExtensionCache\xl_ext_chrome.crx.bak'; o = 'C:\Users\ADMIN\AppData\Local\ChromeExtensionCache\xl_ext_chrome.crx' },
  @{ b = "$root\cef\Local State.bak_diag"; o = "$root\cef\Local State" },
  @{ b = "$root\cef\Default\Preferences.bak_diag"; o = "$root\cef\Default\Preferences" },
  @{ b = "$root\cef\Default\Secure Preferences.bak_diag"; o = "$root\cef\Default\Secure Preferences" },
  @{ b = "$root\Local State.bak_diag"; o = "$root\Local State" }
)
foreach ($p in $pairs) {
  if (Test-Path $p.b) {
    if (Test-Path $p.o) { Remove-Item $p.o -Force -Recurse -ErrorAction SilentlyContinue }
    try { Rename-Item $p.b $p.o -Force -ErrorAction Stop; "  restored $(Split-Path $p.o -Leaf)" } catch { "  ERR $(Split-Path $p.o -Leaf): $($_.Exception.Message)" }
  }
}
Get-ChildItem $root -Recurse -Directory -Filter '*.bak_diag' -ErrorAction SilentlyContinue | ForEach-Object {
  $orig = $_.FullName -replace '\.bak_diag$', ''
  if (Test-Path $orig) { Remove-Item $orig -Recurse -Force -ErrorAction SilentlyContinue }
  try { Rename-Item $_.FullName $orig -Force -ErrorAction Stop; "  restored cache $(Split-Path $orig -Leaf)" } catch {}
}
