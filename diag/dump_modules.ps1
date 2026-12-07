param([string]$Dump = "$env:LOCALAPPDATA\CrashDumps\JSSpace.exe.16260.dmp")
$ErrorActionPreference = 'Stop'
$fs = [IO.File]::OpenRead($Dump)
$br = New-Object IO.BinaryReader($fs)
function U32 { $br.ReadUInt32() }
function U64 { $br.ReadUInt64() }

$null = $br.ReadBytes(4)
$ver = U32; $nstreams = U32; $dirRva = U32
$fs.Position = $dirRva
$dirs = @()
for ($i = 0; $i -lt $nstreams; $i++) { $t = U32; $sz = U32; $rva = U32; $dirs += [pscustomobject]@{ t = $t; sz = $sz; rva = $rva } }

$d = $dirs | Where-Object { $_.t -eq 4 } | Select-Object -First 1
$fs.Position = $d.rva
$count = U32
$mods = @()
for ($i = 0; $i -lt $count; $i++) {
  $base = U64; $size = U32; $chk = U32; $ts = U32; $nameRva = U32
  $fs.Position += 84
  $cur = $fs.Position
  $fs.Position = $nameRva
  $len = U32
  $bytes = $br.ReadBytes([int]$len)
  $name = [Text.Encoding]::Unicode.GetString($bytes)
  $fs.Position = $cur
  $mods += [pscustomobject]@{ base = [uint64]$base; size = [uint64]$size; name = (Split-Path $name -Leaf) }
}
$br.Close(); $fs.Close()

"total modules: $($mods.Count)"
($mods | Sort-Object name | ForEach-Object { "{0,-32} base=0x{1:x}" -f $_.name, $_.base })
