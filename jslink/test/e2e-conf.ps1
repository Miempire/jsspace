$ErrorActionPreference = 'Continue'
$root = 'E:\client for jsspace'
$jsl  = Join-Path $root 'jslink'
$py   = 'C:\Users\ADMIN\AppData\Local\Programs\Python\Python312\python.exe'
$xray = Join-Path $root 'XrayCores\Xray-windows-64\xray.exe'
$net  = Join-Path $jsl 'dotnet\Jsl\bin\Release\net10.0\jsl.exe'
$conf = Join-Path $jsl 'deploy\jsl.conf'
$log  = Join-Path $jsl 'test\logs-conf'
New-Item -ItemType Directory -Force $log | Out-Null
$procs = @()

function Q([string]$s) { '"' + $s + '"' }
function Start-Bg($name, $file, [string]$argstr) {
  $o = Join-Path $log "$name.out.txt"; $e = Join-Path $log "$name.err.txt"
  Remove-Item $o, $e -ErrorAction SilentlyContinue
  $p = Start-Process -FilePath $file -ArgumentList $argstr -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $script:procs += $p
  return $p
}

"== pre-clean =="
Get-CimInstance Win32_Process -Filter "Name='python.exe'" -ErrorAction SilentlyContinue |
  Where-Object { $_.CommandLine -match 'jsl_ref\.py' } | ForEach-Object { try { Stop-Process -Id $_.ProcessId -Force } catch {} }
Get-Process jsl, xray -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500

"== service mode outside SCM (must print hint, exit 1063) =="
$p0 = Start-Process -FilePath $net -ArgumentList ("service --config " + (Q $conf)) -PassThru -WindowStyle Hidden `
      -RedirectStandardOutput (Join-Path $log 'svc.out.txt') -RedirectStandardError (Join-Path $log 'svc.err.txt')
$p0.WaitForExit(8000) | Out-Null
"  exit code: $($p0.ExitCode)"
Get-Content (Join-Path $log 'svc.err.txt') -ErrorAction SilentlyContinue | ForEach-Object { "  $_" }

""
"== console mode with the same conf file =="
Start-Bg 'xray-s' $xray ("run -c " + (Q (Join-Path $jsl 'configs\xray-server.json'))) | Out-Null
Start-Bg 'xray-c' $xray ("run -c " + (Q (Join-Path $jsl 'configs\xray-client.json'))) | Out-Null
Start-Bg 'net-cf' $net  ("server --config " + (Q $conf)) | Out-Null
Start-Bg 'py-c'   $py   ((Q (Join-Path $jsl 'ref\jsl_ref.py')) + " client --listen 127.0.0.1:15616 --udp-listen 127.0.0.1:15617 --server 127.0.0.1:5616 --psk 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff") | Out-Null
Start-Sleep -Seconds 5

"== HTTPS through conf-driven server =="
$r = & curl.exe -sS -m 25 --socks5-hostname 127.0.0.1:10888 'https://example.com/' 2>&1
$flat = ($r -join ' ') -replace '\s+', ' '
if ($flat -match 'Example Domain') { "  PASS  conf file parsed and tunnel works" }
else { "  FAIL  " + $flat.Substring(0, [Math]::Min(200, $flat.Length)) }

"== probe with dead lure (8080 not running) =="
$t = New-Object Net.Sockets.TcpClient
try {
  $t.Connect('127.0.0.1', 5616); $s = $t.GetStream()
  $req = [Text.Encoding]::ASCII.GetBytes("GET / HTTP/1.1`r`nHost: p`r`n`r`n")
  $s.Write($req, 0, $req.Length); $s.Flush()
  $buf = New-Object byte[] 256; $s.ReadTimeout = 4000
  $n = 0; try { $n = $s.Read($buf, 0, 256) } catch { $n = 0 }
  "  bytes back: $n (0 = 静默丢弃, 正常)"
} catch { "  probe err: $($_.Exception.Message)" } finally { $t.Close() }

""
"== server log (conf-driven) =="
Get-Content (Join-Path $log 'net-cf.out.txt') -ErrorAction SilentlyContinue | Select-Object -Last 6 | ForEach-Object { "   $_" }

""
"== cleanup =="
foreach ($p in $procs) { try { if (-not $p.HasExited) { $p.Kill() } } catch {} }
Get-CimInstance Win32_Process -Filter "Name='python.exe'" | Where-Object { $_.CommandLine -match 'jsl_ref' } | ForEach-Object { try { Stop-Process -Id $_.ProcessId -Force } catch {} }
Get-Process jsl, xray -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
"  done"
