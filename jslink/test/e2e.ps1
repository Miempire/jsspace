$ErrorActionPreference = 'Continue'
$root = 'E:\client for jsspace'
$jsl  = Join-Path $root 'jslink'
$py   = 'C:\Users\ADMIN\AppData\Local\Programs\Python\Python312\python.exe'
$xray = Join-Path $root 'XrayCores\Xray-windows-64\xray.exe'
$psk  = '00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff'
$log  = Join-Path $jsl 'test\logs'
New-Item -ItemType Directory -Force $log | Out-Null
$procs = @()

function Q([string]$s) { '"' + $s + '"' }

function Start-Bg($name, $file, [string]$argstr) {
  $o = Join-Path $log "$name.out.txt"
  $e = Join-Path $log "$name.err.txt"
  Remove-Item $o, $e -ErrorAction SilentlyContinue
  $p = Start-Process -FilePath $file -ArgumentList $argstr -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput $o -RedirectStandardError $e
  $script:procs += $p
  return $p
}

$ref = Join-Path $jsl 'ref\jsl_ref.py'
$cfgS = Join-Path $jsl 'configs\xray-server.json'
$cfgC = Join-Path $jsl 'configs\xray-client.json'
$www  = Join-Path $jsl 'test\www'
$echo = Join-Path $jsl 'test\udpecho.py'

"== start =="
# pre-clean stale instances from earlier runs
Get-CimInstance Win32_Process -Filter "Name='python.exe'" -ErrorAction SilentlyContinue |
  Where-Object { $_.CommandLine -match 'jsl_ref\.py|udpecho\.py|http\.server 18080' } |
  ForEach-Object { try { Stop-Process -Id $_.ProcessId -Force } catch {} }
Get-Process xray -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500

Start-Bg 'web'    $py ("-m http.server 18080 --bind 127.0.0.1 --directory " + (Q $www)) | Out-Null
Start-Bg 'echo'   $py ((Q $echo) + " 17001") | Out-Null
Start-Bg 'xray-s' $xray ("run -c " + (Q $cfgS)) | Out-Null
Start-Bg 'xray-c' $xray ("run -c " + (Q $cfgC)) | Out-Null
Start-Bg 'jsl-s'  $py ((Q $ref) + " server --listen 0.0.0.0:5616 --upstream 127.0.0.1:5617 --udp-upstream 127.0.0.1:5620 --lure 127.0.0.1:18080 --psk " + $psk) | Out-Null
Start-Bg 'jsl-c'  $py ((Q $ref) + " client --listen 127.0.0.1:15616 --udp-listen 127.0.0.1:15617 --server 127.0.0.1:5616 --psk " + $psk) | Out-Null
Start-Bg 'jsl-su' $py ((Q $ref) + " server --listen 127.0.0.1:5621 --upstream 127.0.0.1:5699 --udp-upstream 127.0.0.1:17001 --psk " + $psk) | Out-Null
Start-Bg 'jsl-cu' $py ((Q $ref) + " client --listen 127.0.0.1:15620 --udp-listen 127.0.0.1:15621 --server 127.0.0.1:5621 --psk " + $psk) | Out-Null
# raw TCP echo pair, to test JSL itself without xray in the path
Start-Bg 'echo2'  $py ((Q (Join-Path $jsl 'test\tcp_echo.py')) + " 17002") | Out-Null
Start-Bg 'jsl-st' $py ((Q $ref) + " server --listen 127.0.0.1:5623 --upstream 127.0.0.1:17002 --udp-upstream 127.0.0.1:17002 --psk " + $psk) | Out-Null
Start-Bg 'jsl-ct' $py ((Q $ref) + " client --listen 127.0.0.1:15622 --udp-listen 127.0.0.1:15623 --server 127.0.0.1:5623 --psk " + $psk) | Out-Null
Start-Sleep -Seconds 5

"  listeners:"
foreach ($prt in 18080, 5616, 15616, 5617, 10888, 5621, 15621) {
  $ok = (Test-NetConnection -ComputerName 127.0.0.1 -Port $prt -InformationLevel Quiet -WarningAction SilentlyContinue)
  "    {0,-6} {1}" -f $prt, $(if ($ok) { 'LISTEN' } else { '-' })
}
$udp = (Get-NetUDPEndpoint -LocalPort 5616 -ErrorAction SilentlyContinue)
"    udp 5616 : " + $(if ($udp) { 'BOUND' } else { '-' })

""
"== TEST 0: raw TCP echo through JSL only (no xray) =="
$t0 = New-Object Net.Sockets.TcpClient
try {
  $t0.Connect('127.0.0.1', 15622)
  $s0 = $t0.GetStream()
  $b0 = [Text.Encoding]::ASCII.GetBytes('HELLO')
  $s0.Write($b0, 0, $b0.Length); $s0.Flush()
  $rb = New-Object byte[] 128
  $s0.ReadTimeout = 5000
  $n0 = $s0.Read($rb, 0, 128)
  $txt0 = [Text.Encoding]::ASCII.GetString($rb, 0, $n0)
  if ($txt0 -eq 'TCPECHO:HELLO') { "  PASS  JSL stream round-trip: $txt0" } else { "  FAIL  got: [$txt0]" }
} catch { "  FAIL  $($_.Exception.Message)" } finally { $t0.Close() }

""
"== TEST 1: HTTPS through full tunnel (public origin) =="
$r1 = & curl.exe -sS -m 25 --socks5-hostname 127.0.0.1:10888 'https://example.com/' 2>&1
$flat = ($r1 -join ' ') -replace '\s+', ' '
if ($flat -match 'Example Domain') { "  PASS  real HTTPS request completed through browser->xray->JSL->xray->internet" }
elseif ($flat -match '<title>') { "  PASS  got HTML through tunnel" }
else { "  FAIL  " + $flat.Substring(0, [Math]::Min(240, $flat.Length)) }

""
"== TEST 2: active probe, plain HTTP to the JSL port =="
$tcp = New-Object Net.Sockets.TcpClient
try {
  $tcp.Connect('127.0.0.1', 5616)
  $st = $tcp.GetStream()
  $req = [Text.Encoding]::ASCII.GetBytes("GET / HTTP/1.1`r`nHost: probe.example`r`nConnection: close`r`n`r`n")
  $st.Write($req, 0, $req.Length); $st.Flush()
  $buf = New-Object byte[] 512
  $st.ReadTimeout = 5000
  try { $n = $st.Read($buf, 0, 512) } catch { $n = 0 }
  if ($n -gt 0) {
    $txt = [Text.Encoding]::ASCII.GetString($buf, 0, $n)
    "  got $n bytes, first line: " + ($txt -split "`r`n")[0]
    if ($txt -match 'HTTP/1\.[01] 200') { "  PASS  probe served by lure site, no JSL fingerprint" }
  } else {
    "  PASS  probe got zero bytes (silent drop)"
  }
} catch { "  probe error: $($_.Exception.Message)" } finally { $tcp.Close() }

""
"== TEST 3: UDP datagram through JSL =="
$u = New-Object Net.Sockets.UdpClient
try {
  $payload = [Text.Encoding]::ASCII.GetBytes('PING123')
  [void]$u.Send($payload, $payload.Length, '127.0.0.1', 15621)
  $u.Client.ReceiveTimeout = 6000
  $ep = New-Object Net.IPEndPoint([Net.IPAddress]::Any, 0)
  $resp = $u.Receive([ref]$ep)
  $txt = [Text.Encoding]::ASCII.GetString($resp)
  if ($txt -eq 'ECHO:PING123') { "  PASS  udp round-trip: $txt" } else { "  FAIL  got: $txt" }
} catch { "  FAIL  udp: $($_.Exception.Message)" } finally { $u.Close() }

""
"== TEST 4: wrong PSK must be rejected =="
$bad = ((& $py $ref genpsk) | Out-String).Trim()
$p9 = Start-Process -FilePath $py -ArgumentList ((Q $ref) + " client --listen 127.0.0.1:25616 --udp-listen 127.0.0.1:25617 --server 127.0.0.1:5616 --psk " + $bad) -PassThru -WindowStyle Hidden -RedirectStandardError (Join-Path $log 'badpsk.err.txt') -RedirectStandardOutput (Join-Path $log 'badpsk.out.txt')
Start-Sleep -Seconds 2
$bt = New-Object Net.Sockets.TcpClient
try {
  $bt.Connect('127.0.0.1', 25616)
  $bs = $bt.GetStream()
  $hi = [Text.Encoding]::ASCII.GetBytes('x')
  $bs.Write($hi, 0, 1); $bs.Flush()
  $bb = New-Object byte[] 64
  $bs.ReadTimeout = 3000
  $bn = 0
  try { $bn = $bs.Read($bb, 0, 64) } catch { $bn = 0 }
  if ($bn -eq 0) { "  PASS  wrong PSK -> server silently closed (no oracle)" } else { "  FAIL  got $bn bytes" }
} catch { "  FAIL  " + $_.Exception.Message } finally { $bt.Close(); try { $p9.Kill() } catch {} }

""
"== server log =="
foreach ($f in @('jsl-s.out.txt','jsl-s.err.txt','jsl-c.out.txt','jsl-c.err.txt','xray-s.err.txt','xray-c.err.txt','jsl-su.out.txt','jsl-cu.out.txt')) {
  $p = Join-Path $log $f
  if (Test-Path $p) {
    $c = Get-Content $p -Tail 10
    if ($c) { "--- $f"; $c | ForEach-Object { "    $_" } }
  }
}

""
"== cleanup =="
foreach ($p in $procs) { try { if (-not $p.HasExited) { $p.Kill() } } catch {} }
Get-Process xray -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
"  done"
