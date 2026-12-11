$ErrorActionPreference = 'Continue'
$root = 'E:\client for jsspace'
$jsl  = Join-Path $root 'jslink'
$py   = 'C:\Users\ADMIN\AppData\Local\Programs\Python\Python312\python.exe'
$xray = Join-Path $root 'XrayCores\Xray-windows-64\xray.exe'
$net  = Join-Path $jsl 'dotnet\Jsl\bin\Release\net10.0\jsl.exe'
$psk  = '00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff'
$log  = Join-Path $jsl 'test\logs-net'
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
  Where-Object { $_.CommandLine -match 'jsl_ref\.py|udpecho\.py|tcp_echo\.py|http\.server 18080' } |
  ForEach-Object { try { Stop-Process -Id $_.ProcessId -Force } catch {} }
Get-Process jsl, xray -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 600

$ref   = Join-Path $jsl 'ref\jsl_ref.py'
$cfgS  = Join-Path $jsl 'configs\xray-server.json'
$cfgC  = Join-Path $jsl 'configs\xray-client.json'
$udpe  = Join-Path $jsl 'test\udpecho.py'
$tcpe  = Join-Path $jsl 'test\tcp_echo.py'
$www   = Join-Path $jsl 'test\www'

"== start =="
Start-Bg 'web'    $py   ("-m http.server 18080 --bind 127.0.0.1 --directory " + (Q $www)) | Out-Null
Start-Bg 'xray-s' $xray ("run -c " + (Q $cfgS)) | Out-Null
Start-Bg 'xray-c' $xray ("run -c " + (Q $cfgC)) | Out-Null
Start-Bg 'udpe'   $py   ((Q $udpe) + " 17001") | Out-Null
Start-Bg 'tcpe'   $py   ((Q $tcpe) + " 17002") | Out-Null
# main pair: net10 server <-> python client (interop)
Start-Bg 'net-s'  $net  ("server --listen 0.0.0.0:5616 --upstream 127.0.0.1:5617 --udp-upstream 127.0.0.1:5620 --lure 127.0.0.1:18080 --pad-max 96 --psk " + $psk) | Out-Null
Start-Bg 'py-c'   $py   ((Q $ref) + " client --listen 127.0.0.1:15616 --udp-listen 127.0.0.1:15617 --server 127.0.0.1:5616 --psk " + $psk) | Out-Null
# second pair: net10 server (echo upstream) + python client / net10 client
Start-Bg 'net-su' $net  ("server --listen 127.0.0.1:5621 --upstream 127.0.0.1:17002 --udp-upstream 127.0.0.1:17001 --psk " + $psk) | Out-Null
Start-Bg 'py-cu'  $py   ((Q $ref) + " client --listen 127.0.0.1:15620 --udp-listen 127.0.0.1:15621 --server 127.0.0.1:5621 --psk " + $psk) | Out-Null
Start-Bg 'net-c'  $net  ("client --listen 127.0.0.1:15622 --udp-listen 127.0.0.1:15623 --server 127.0.0.1:5621 --pad-max 96 --psk " + $psk) | Out-Null
Start-Sleep -Seconds 5

""
"== TEST 1: net10 server + python client, real HTTPS =="
$r1 = & curl.exe -sS -m 25 --socks5-hostname 127.0.0.1:10888 'https://example.com/' 2>&1
$flat = ($r1 -join ' ') -replace '\s+', ' '
if ($flat -match 'Example Domain') { "  PASS  interop + full tunnel: net10 server <-> python client" }
else { "  FAIL  " + $flat.Substring(0, [Math]::Min(220, $flat.Length)) }

""
"== TEST 2: probe against net10 server (lure enabled) =="
$tcp = New-Object Net.Sockets.TcpClient
try {
  $tcp.Connect('127.0.0.1', 5616)
  $st = $tcp.GetStream()
  $req = [Text.Encoding]::ASCII.GetBytes("GET / HTTP/1.1`r`nHost: probe.example`r`nConnection: close`r`n`r`n")
  $st.Write($req, 0, $req.Length); $st.Flush()
  $buf = New-Object byte[] 512
  $st.ReadTimeout = 5000
  $n = 0; try { $n = $st.Read($buf, 0, 512) } catch { $n = 0 }
  if ($n -gt 0) {
    $txt = [Text.Encoding]::ASCII.GetString($buf, 0, $n)
    "  got $n bytes: " + ($txt -split "`r`n")[0]
    if ($txt -match 'HTTP/1\.[01] 200') { "  PASS  probe served by lure site, no JSL fingerprint" }
  } else { "  PASS  zero bytes back (silent drop)" }
} catch { "  probe err: $($_.Exception.Message)" } finally { $tcp.Close() }

""
"== TEST 3: UDP, python client -> net10 server -> echo =="
$u = New-Object Net.Sockets.UdpClient
try {
  $p = [Text.Encoding]::ASCII.GetBytes('PING-PY')
  [void]$u.Send($p, $p.Length, '127.0.0.1', 15621)
  $u.Client.ReceiveTimeout = 6000
  $ep = New-Object Net.IPEndPoint([Net.IPAddress]::Any, 0)
  $resp = $u.Receive([ref]$ep)
  $txt = [Text.Encoding]::ASCII.GetString($resp)
  if ($txt -eq 'ECHO:PING-PY') { "  PASS  $txt" } else { "  FAIL  got [$txt]" }
} catch { "  FAIL  $($_.Exception.Message)" } finally { $u.Close() }

""
"== TEST 4: wrong PSK -> silent close =="
$bad = ((& $net genpsk) | Out-String).Trim()
"  generated wrong psk len=$($bad.Length)"
$p9 = Start-Bg 'bad' $py ((Q $ref) + " client --listen 127.0.0.1:25616 --server 127.0.0.1:5616 --psk " + $bad)
Start-Sleep -Seconds 2
$bt = New-Object Net.Sockets.TcpClient
try {
  $bt.Connect('127.0.0.1', 25616)
  $bs = $bt.GetStream()
  $h = [Text.Encoding]::ASCII.GetBytes('x'); $bs.Write($h, 0, 1); $bs.Flush()
  $bb = New-Object byte[] 64; $bs.ReadTimeout = 4000
  $bn = 0; try { $bn = $bs.Read($bb, 0, 64) } catch { $bn = 0 }
  if ($bn -eq 0) { "  PASS  closed with no data" } else { "  FAIL  $bn bytes" }
} catch { "  FAIL  " + $_.Exception.Message } finally { $bt.Close(); try { $p9.Kill() } catch {} }

""
"== TEST 5: net10 client -> net10 server, raw TCP echo =="
$t5 = New-Object Net.Sockets.TcpClient
try {
  $t5.Connect('127.0.0.1', 15622)
  $s5 = $t5.GetStream()
  $b5 = [Text.Encoding]::ASCII.GetBytes('HELLO-NET')
  $s5.Write($b5, 0, $b5.Length); $s5.Flush()
  $rb = New-Object byte[] 128; $s5.ReadTimeout = 5000
  $n5 = $s5.Read($rb, 0, 128)
  $txt5 = [Text.Encoding]::ASCII.GetString($rb, 0, $n5)
  if ($txt5 -eq 'TCPECHO:HELLO-NET') { "  PASS  both .NET: $txt5" } else { "  FAIL  got [$txt5]" }
} catch { "  FAIL  $($_.Exception.Message)" } finally { $t5.Close() }

""
"== TEST 6: UDP through net10 client =="
$u6 = New-Object Net.Sockets.UdpClient
try {
  $p6 = [Text.Encoding]::ASCII.GetBytes('PING-NET')
  [void]$u6.Send($p6, $p6.Length, '127.0.0.1', 15623)
  $u6.Client.ReceiveTimeout = 6000
  $ep6 = New-Object Net.IPEndPoint([Net.IPAddress]::Any, 0)
  $r6 = $u6.Receive([ref]$ep6)
  $t6 = [Text.Encoding]::ASCII.GetString($r6)
  if ($t6 -eq 'ECHO:PING-NET') { "  PASS  $t6" } else { "  FAIL  got [$t6]" }
} catch { "  FAIL  $($_.Exception.Message)" } finally { $u6.Close() }

""
"== net10 server log =="
Get-Content (Join-Path $log 'net-s.out.txt') -ErrorAction SilentlyContinue | Select-Object -Last 12 | ForEach-Object { "   $_" }
"== net10 client log =="
Get-Content (Join-Path $log 'net-c.out.txt') -ErrorAction SilentlyContinue | Select-Object -Last 8 | ForEach-Object { "   $_" }
"== error logs =="
foreach ($f in 'net-s.err.txt','net-c.err.txt') {
  $c = Get-Content (Join-Path $log $f) -ErrorAction SilentlyContinue | Select-Object -Last 5
  if ($c) { "--- $f"; $c | ForEach-Object { "   $_" } }
}

""
"== cleanup =="
foreach ($p in $procs) { try { if (-not $p.HasExited) { $p.Kill() } } catch {} }
Get-CimInstance Win32_Process -Filter "Name='python.exe'" -ErrorAction SilentlyContinue |
  Where-Object { $_.CommandLine -match 'jsl_ref\.py|udpecho\.py|tcp_echo\.py|http\.server 18080' } |
  ForEach-Object { try { Stop-Process -Id $_.ProcessId -Force } catch {} }
Get-Process jsl, xray -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
"  done"
