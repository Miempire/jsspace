# 复现"文件被占用"并验证新版安装脚本的 Stop-Existing + Copy-Retry
$ErrorActionPreference = 'Continue'
$dist = 'E:\client for jsspace\jslink\dist\jsl-server-win-x64'
$tmp  = Join-Path $env:TEMP 'jsllock'
if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue }
New-Item -ItemType Directory -Force $tmp | Out-Null

$exe  = Join-Path $tmp 'jsl.exe'
$conf = Join-Path $tmp 'jsl.conf'
Copy-Item (Join-Path $dist 'jsl.exe') $exe -Force
Copy-Item (Join-Path $dist 'jsl.conf') $conf -Force
$psk = (& $exe genpsk).Trim()
(Get-Content $conf -Raw -Encoding UTF8) -replace '(?m)^\s*psk\s*=.*$', "psk=$psk" | Set-Content $conf -Encoding UTF8

"== 1) 起一个进程占住 jsl.exe =="
$holder = Start-Process -FilePath $exe -ArgumentList ("server --config `"$conf`" --listen 127.0.0.1:5699") -PassThru -WindowStyle Hidden
Start-Sleep -Seconds 3
"  holder pid: $($holder.Id)  running: $(-not $holder.HasExited)"

"== 2) 直接覆盖应该失败 =="
try { Copy-Item (Join-Path $dist 'jsl.exe') $exe -Force -ErrorAction Stop; "  UNEXPECTED: copy succeeded" }
catch { "  OK, copy blocked as expected: $($_.Exception.Message.Split([char]10)[0])" }

"== 3) 跑新版脚本里的 Stop-Existing + Copy-Retry =="
function Stop-Existing {
    param([string]$Name, [string]$Dir)
    $svc = Get-Service -Name $Name -ErrorAction SilentlyContinue
    if ($svc) {
        try { Stop-Service -Name $Name -Force -ErrorAction SilentlyContinue } catch {}
        $deadline = (Get-Date).AddSeconds(15)
        while ((Get-Date) -lt $deadline) {
            $s = Get-Service -Name $Name -ErrorAction SilentlyContinue
            if ($null -eq $s -or $s.Status -eq 'Stopped') { break }
            Start-Sleep -Milliseconds 500
        }
        sc.exe delete $Name | Out-Null
    }
    $all = Get-CimInstance Win32_Process -Filter "Name='jsl.exe'" -ErrorAction SilentlyContinue
    $targets = $all | Where-Object {
        ($_.ExecutablePath -and $_.ExecutablePath -like "$Dir*") -or
        ($_.CommandLine -and $_.CommandLine -match 'service\s+--config')
    }
    foreach ($p in $targets) {
        Write-Host "  killing jsl.exe pid $($p.ProcessId)"
        try { Stop-Process -Id $p.ProcessId -Force -ErrorAction Stop } catch {}
    }
    if ($targets) { Start-Sleep -Milliseconds 1200 }
}

function Copy-Retry {
    param([string]$From, [string]$To, [int]$Seconds = 20)
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ($true) {
        try { Copy-Item -Path $From -Destination $To -Force -ErrorAction Stop; return }
        catch {
            if ((Get-Date) -ge $deadline) { throw }
            Start-Sleep -Milliseconds 700
        }
    }
}

$before = (Get-FileHash $exe -Algorithm SHA256).Hash
Stop-Existing -Name 'JSL-NOTEXIST' -Dir $tmp
Copy-Retry (Join-Path $dist 'jsl.exe') $exe
$after = (Get-FileHash $exe -Algorithm SHA256).Hash
$srcHash = (Get-FileHash (Join-Path $dist 'jsl.exe') -Algorithm SHA256).Hash

"  copy after kill: " + $(if ($after -eq $srcHash) { 'OK (matches source)' } else { 'FAILED' })
"  holder exited : " + $holder.HasExited
"  leftover proc : " + (Get-CimInstance Win32_Process -Filter "Name='jsl.exe'" | Where-Object { $_.ExecutablePath -like "$tmp*" } | Measure-Object).Count
Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
