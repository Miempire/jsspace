$ErrorActionPreference = 'Continue'
$exe = 'C:\Program Files\JSSpace\JSSpace.exe'
$before = (Get-Date)

"== IFEO / AppCompat shims for JSSpace =="
foreach ($k in @(
    'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\JSSpace.exe',
    'HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\JSSpace.exe')) {
  if (Test-Path $k) { "  KEY $k"; Get-ItemProperty $k | Format-List | Out-String -Width 200 } else { "  -- $k" }
}
foreach ($k in @(
    'HKCU:\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers',
    'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers')) {
  if (Test-Path $k) {
    $p = Get-ItemProperty $k
    $hit = $p.PSObject.Properties | Where-Object { $_.Name -match 'JSSpace' }
    if ($hit) { $hit | ForEach-Object { "  COMPAT {0} = {1}" -f $_.Name, $_.Value } } else { "  -- no JSSpace entry in $k" }
  }
}

"== OS build =="
$os = Get-CimInstance Win32_OperatingSystem
"  {0} build {1}.{2}" -f $os.Caption, $os.BuildNumber, $os.Version

function Try-Run($name, [string[]]$argv, [int]$sec = 14) {
  try { $p = Start-Process -FilePath $exe -ArgumentList $argv -PassThru -ErrorAction Stop } catch { "RESULT $name : START-FAIL $($_.Exception.Message)"; return }
  $sw = [Diagnostics.Stopwatch]::StartNew()
  $sawWin = $false
  while (-not $p.HasExited -and $sw.Elapsed.TotalSeconds -lt $sec) {
    Start-Sleep -Milliseconds 300
    if (-not $sawWin) { $p.Refresh(); if ($p.MainWindowHandle -ne [IntPtr]::Zero) { $sawWin = $true } }
  }
  if ($p.HasExited) { "RESULT {0,-22} : EXITED code={1} {2:N1}s window={3}" -f $name, $p.ExitCode, $sw.Elapsed.TotalSeconds, $sawWin }
  else { "RESULT {0,-22} : ALIVE {1:N1}s window={2} (killed)" -f $name, $sw.Elapsed.TotalSeconds, $sawWin; try { $p.Kill() } catch {} }
  Start-Sleep -Seconds 1
}

Try-Run 'single-process'      @('--single-process') 14
Try-Run 'in-process-gpu'      @('--in-process-gpu') 14
Try-Run 'no-vulkan-nodcomp'   @('--disable-features=Vulkan,UseSkiaRenderer', '--disable-direct-composition') 14
Try-Run 'gpu-sandbox-off'     @('--disable-gpu-sandbox', '--no-sandbox', '--disable-gpu') 14

"== crash events since start =="
$ev = Get-WinEvent -FilterHashtable @{LogName = 'Application'; StartTime = $before; Id = 1000 } -ErrorAction SilentlyContinue |
      Where-Object { $_.Message -match 'JSSpace' }
if (-not $ev) { "  none" } else {
  $ev | ForEach-Object {
    $m = $_.Message -replace "[\r\n]+", ' '
    $off = '?'; if ($m -match '(0x[0-9a-fA-F]{12,16})') { $off = $matches[1] }
    $mod = '?'; $mm = [regex]::Matches($m, '[A-Za-z0-9_.]+\.dll'); if ($mm.Count -gt 0) { $mod = $mm[0].Value }
    "{0:HH:mm:ss} off={1} mod={2}" -f $_.TimeCreated, $off, $mod
  }
}
