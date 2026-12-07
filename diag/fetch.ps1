$ErrorActionPreference = 'Continue'
$urls = @(
  'https://jsspace.xyz:8443/',
  'https://jsspace.xyz:8443/uploads/poc.html',
  'https://jsspace.xyz:8443/uploads/player-setup.hta',
  'https://jsspace.xyz:8443/uploads/probe.html'
)
$tmp = Join-Path $env:TEMP 'dl.tmp'
foreach ($u in $urls) {
  "=== $u"
  $hdr = & curl.exe -k -sS -m 12 -D - -o $tmp $u 2>&1
  ($hdr | Select-Object -First 8) -join "`n"
  if (Test-Path $tmp) {
    $len = (Get-Item $tmp).Length
    "  body_len=$len"
    if ($len -gt 0) {
      $t = Get-Content $tmp -Raw -Encoding UTF8
      if ($null -eq $t) { $t = '' }
      $flat = $t -replace "[\r\n]+", ' '
      $n = [Math]::Min(240, $flat.Length)
      "  head: " + $flat.Substring(0, $n)
    }
    Remove-Item $tmp -Force -ErrorAction SilentlyContinue
  }
  ""
}
