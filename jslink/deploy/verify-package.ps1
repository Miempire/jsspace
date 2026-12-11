$ErrorActionPreference = 'Continue'
$root = 'E:\client for jsspace'
$jsl  = Join-Path $root 'jslink'
$dist = Join-Path $jsl 'dist\jsl-server-win-x64'
$py   = 'C:\Users\ADMIN\AppData\Local\Programs\Python\Python312\python.exe'
$xray = Join-Path $root 'XrayCores\Xray-windows-64\xray.exe'
$log  = Join-Path $jsl 'test\logs-pkg'
New-Item -ItemType Directory -Force $log | Out-Null
$procs = @()

function Q([string]$s) { '"' + $s + '"' }
function Start-Bg($name, $file, [string]$argstr) {
  $o = Join-Path $log "$name.out.txt"; $e = Join-Path $log "$name.err.txt"
  Remove-Item $o, $e -ErrorAction SilentlyContinue
  $p = Start-Process -FilePath $file -ArgumentList $argstr -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $script:procs += $p; return $p
}

"== pre-clean =="
Get-CimInstance Win32_Process -Filter "Name='python.exe'" | Where-Object { $_.CommandLine -match 'jsl_ref' } | ForEach-Object { try { Stop-Process -Id $_.ProcessId -Force } catch {} }
Get-Process jsl, xray -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500

# packaged conf copy with a real psk
$conf = Join-Path $log 'jsl.conf'
$psk  = (& (Join-Path $dist 'jsl.exe') genpsk).Trim()
(Get-Content (Join-Path $dist 'jsl.conf') -Raw -Encoding UTF8) -replace '(?m)^\s*psk\s*=.*$', "psk=$psk" |
  Set-Content $conf -Encoding UTF8
"psk: $psk"

"== start packaged server (service subcommand, console host) =="
Start-Bg 'xray-s' $xray ("run -c " + (Q (Join-Path $jsl 'configs\xray-server.json'))) | Out-Null
Start-Bg 'xray-c' $xray ("run -c " + (Q (Join-Path $jsl 'configs\xray-client.json'))) | Out-Null
Start-Bg 'pkg-s'  (Join-Path $dist 'jsl.exe') ("service --config " + (Q $conf) + " --log " + (Q (Join-Path $log 'pkg.log'))) | Out-Null
Start-Bg 'py-c'   $py ((Q (Join-Path $jsl 'ref\jsl_ref.py')) + " client --listen 127.0.0.1:15616 --udp-listen 127.0.0.1:15617 --server 127.0.0.1:5616 --psk " + $psk) | Out-Null
Start-Sleep -Seconds 5

"== listeners =="
"  tcp 5616: " + ((Test-NetConnection 127.0.0.1 -Port 5616 -InformationLevel Quiet -WarningAction SilentlyContinue))
"  udp 5616: " + [bool](Get-NetUDPEndpoint -LocalPort 5616 -ErrorAction SilentlyContinue)
"  tcp 5617: " + ((Test-NetConnection 127.0.0.1 -Port 5617 -InformationLevel Quiet -WarningAction SilentlyContinue))
"  tcp 10888: " + ((Test-NetConnection 127.0.0.1 -Port 10888 -InformationLevel Quiet -WarningAction SilentlyContinue))

"== HTTPS through the packaged binary =="
$r = & curl.exe -sS -m 25 --socks5-hostname 127.0.0.1:10888 'https://example.com/' 2>&1
$flat = ($r -join ' ') -replace '\s+', ' '
if ($flat -match 'Example Domain') { "  PASS  packaged jsl.exe serves real traffic" }
else { "  FAIL  " + $flat.Substring(0, [Math]::Min(240, $flat.Length)) }

"== probe =="
$t = New-Object Net.Sockets.TcpClient
try {
  $t.Connect('127.0.0.1', 5616); $s = $t.GetStream()
  $req = [Text.Encoding]::ASCII.GetBytes("GET / HTTP/1.1`r`nHost: p`r`n`r`n")
  $s.Write($req, 0, $req.Length); $s.Flush()
  $buf = New-Object byte[] 128; $s.ReadTimeout = 4000
  $n = 0; try { $n = $s.Read($buf, 0, 128) } catch { $n = 0 }
  "  bytes back: $n"
} catch { "  err $($_.Exception.Message)" } finally { $t.Close() }

"== pkg log =="
Get-Content (Join-Path $log 'pkg.log') -ErrorAction SilentlyContinue | Select-Object -Last 8 | ForEach-Object { "   $_" }

"== cleanup =="
foreach ($p in $procs) { try { if (-not $p.HasExited) { $p.Kill() } } catch {} }
Get-CimInstance Win32_Process -Filter "Name='python.exe'" | Where-Object { $_.CommandLine -match 'jsl_ref' } | ForEach-Object { try { Stop-Process -Id $_.ProcessId -Force } catch {} }
Get-Process jsl, xray -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
"  done"
