$ErrorActionPreference = 'Continue'
"== TLS check WITHOUT -k =="
& curl.exe -sS -m 12 -o NUL -D - 'https://jsspace.xyz:8443/' 2>&1 | Select-Object -First 6

"== cert details (-k -v) =="
$v = & curl.exe -k -sS -m 12 -o NUL -v 'https://jsspace.xyz:8443/' 2>&1
$v | Where-Object { $_ -match 'SSL|TLS|certificate|subject|issuer|start date|expire date|CN=|error|alert' } | ForEach-Object { "  $_" }
