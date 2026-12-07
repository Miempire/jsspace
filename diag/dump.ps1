param([string]$Dump = "$env:LOCALAPPDATA\CrashDumps\JSSpace.exe.16260.dmp")
$ErrorActionPreference = 'Stop'
$fs = [IO.File]::OpenRead($Dump)
$br = New-Object IO.BinaryReader($fs)
function U32 { $br.ReadUInt32() }
function U64 { $br.ReadUInt64() }

$sig = $br.ReadBytes(4)
$ver = U32; $nstreams = U32; $dirRva = U32
"file      : {0}" -f (Split-Path $Dump -Leaf)
"streams   : {0}" -f $nstreams

$fs.Position = $dirRva
$dirs = @()
for ($i = 0; $i -lt $nstreams; $i++) {
  $t = U32; $sz = U32; $rva = U32
  $dirs += [pscustomobject]@{ t = $t; sz = $sz; rva = $rva }
}
"types     : {0}" -f (($dirs | ForEach-Object { $_.t }) -join ',')

# ---- modules ----
$mods = @()
$d = $dirs | Where-Object { $_.t -eq 4 } | Select-Object -First 1
if ($d) {
  $fs.Position = $d.rva
  $count = U32
  for ($i = 0; $i -lt $count; $i++) {
    $base = U64; $size = U32; $chk = U32; $ts = U32; $nameRva = U32
    $fs.Position += 84
    $cur = $fs.Position
    $fs.Position = $nameRva
    $len = U32
    $bytes = $br.ReadBytes([int]$len)
    $name = [Text.Encoding]::Unicode.GetString($bytes)
    $fs.Position = $cur
    $mods += [pscustomobject]@{ base = [uint64]$base; size = [uint64]$size; end = [uint64]$base + [uint64]$size; name = (Split-Path $name -Leaf) }
  }
  "modules   : {0}" -f $mods.Count
}

function Resolve-Addr([uint64]$v) {
  foreach ($m in $mods) { if ($v -ge $m.base -and $v -lt $m.end) { return ('{0}+0x{1:x}' -f $m.name, ($v - $m.base)) } }
  return $null
}

# ---- exception ----
$ex = $null
$d = $dirs | Where-Object { $_.t -eq 6 } | Select-Object -First 1
if ($d) {
  $fs.Position = $d.rva
  $tid = U32; $fs.Position += 4
  $code = U32; $flags = U32; $rec = U64; $addr = U64; $npar = U32; $fs.Position += 4
  $inf = @(); for ($i = 0; $i -lt 15; $i++) { $inf += U64 }
  $ctxSize = U32; $ctxRva = U32
  $ex = [pscustomobject]@{ tid = $tid; code = $code; addr = $addr; npar = $npar; inf = $inf; ctxrva = $ctxRva; ctxsize = $ctxSize }
  "thread id : {0}" -f $tid
  "exc code  : 0x{0:x8}" -f $code
  "exc addr  : 0x{0:x} -> {1}" -f $addr, (Resolve-Addr $addr)
  $p = @(); for ($i = 0; $i -lt $npar; $i++) { $p += ('0x{0:x}' -f $inf[$i]) }
  if ($p) { "exc params: {0}" -f ($p -join ' ') }
}

# ---- registers ----
if ($ex -and $ex.ctxrva) {
  $fs.Position = $ex.ctxrva
  $ctx = $br.ReadBytes([int]$ex.ctxsize)
  $rip = [BitConverter]::ToUInt64($ctx, 0xF8)
  $rsp = [BitConverter]::ToUInt64($ctx, 0x98)
  $rbp = [BitConverter]::ToUInt64($ctx, 0xA0)
  $rax = [BitConverter]::ToUInt64($ctx, 0x78)
  $rcx = [BitConverter]::ToUInt64($ctx, 0x80)
  "rip       : 0x{0:x} -> {1}" -f $rip, (Resolve-Addr $rip)
  "rsp       : 0x{0:x}" -f $rsp
  "rbp       : 0x{0:x}" -f $rbp
  "rax       : 0x{0:x}" -f $rax
  "rcx       : 0x{0:x}" -f $rcx
}

# ---- threads ----
$threads = @()
$d = $dirs | Where-Object { $_.t -eq 3 } | Select-Object -First 1
if ($d) {
  $fs.Position = $d.rva
  $count = U32
  for ($i = 0; $i -lt $count; $i++) {
    $tid = U32; $susp = U32; $pc = U32; $pri = U32; $teb = U64
    $ss = U64; $ssz = U32; $srva = U32
    $csz = U32; $crva = U32
    $threads += [pscustomobject]@{ tid = $tid; ss = $ss; ssz = $ssz; srva = $srva; csz = $csz; crva = $crva }
  }
  "threads   : {0}" -f $threads.Count
}

# ---- stack scan of faulting thread ----
if ($ex) {
  $th = $threads | Where-Object { $_.tid -eq $ex.tid } | Select-Object -First 1
  if ($th -and $th.ssz -gt 0) {
    $fs.Position = $th.srva
    $buf = $br.ReadBytes([int]$th.ssz)
    "stack     : 0x{0:x} len=0x{1:x}" -f $th.ss, $th.ssz
    $startOff = 0
    if ($rsp -ge $th.ss -and ($rsp - $th.ss) -lt $th.ssz) { $startOff = [int]($rsp - $th.ss) }

    # 1) saved return address at [rsp]
    if ($startOff + 8 -le $buf.Length) {
      $v = [BitConverter]::ToUInt64($buf, $startOff)
      "ret[rsp]  : 0x{0:x} -> {1}" -f $v, (Resolve-Addr $v)
    }

    "--- stack scan (module pointers) ---"
    $seen = @{}
    $hits = 0
    for ($o = $startOff; $o + 8 -le $buf.Length -and $hits -lt 70; $o += 8) {
      $v = [BitConverter]::ToUInt64($buf, $o)
      if ($v -lt 0x10000) { continue }
      $r = Resolve-Addr $v
      if ($r) {
        $key = $r
        if ($seen.ContainsKey($key)) { continue }
        $seen[$key] = 1
        "{0,-46}  [rsp+0x{1:x}]" -f $r, ($o - $startOff)
        $hits++
      }
    }
  }
}
$br.Close(); $fs.Close()
