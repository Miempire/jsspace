$ErrorActionPreference = 'Stop'
$out = Join-Path $PSScriptRoot 'dist'
New-Item -ItemType Directory -Force $out | Out-Null
$files = 'index.html','app.js','sport.js','swcrypto.js','swgt4.js','swrun.js','swapi.js','swmap.js','mapui.js','leaflet.js','leaflet.css','style.css' | ForEach-Object { Join-Path $PSScriptRoot "src\$_" }
Compress-Archive -LiteralPath $files -DestinationPath (Join-Path $out 'run-journal.zip') -Force
