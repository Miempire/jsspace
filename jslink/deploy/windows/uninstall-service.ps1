# Remove the JSL Windows service and its firewall rules.
# powershell -ExecutionPolicy Bypass -File uninstall-service.ps1
param(
    [string]$ServiceName = 'JSL',
    [int]$Port = 5616,
    [string]$InstallDir = 'C:\jsl',
    [switch]$KeepFiles
)

$ErrorActionPreference = 'Continue'

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$p = New-Object Security.Principal.WindowsPrincipal($id)
if (-not $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw "Needs elevated PowerShell (Run as Administrator)."
}

$svc = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
if ($svc) {
    if ($svc.Status -ne 'Stopped') { Stop-Service -Name $ServiceName -Force }
    Start-Sleep -Seconds 1
    sc.exe delete $ServiceName | Out-Null
    Write-Host "Service removed: $ServiceName"
} else {
    Write-Host "Service $ServiceName not found."
}

foreach ($proto in 'TCP', 'UDP') {
    $rname = "JSL $Port $proto"
    Remove-NetFirewallRule -DisplayName $rname -ErrorAction SilentlyContinue
    Write-Host "Firewall rule removed: $rname"
}

if (-not $KeepFiles -and (Test-Path $InstallDir)) {
    Remove-Item $InstallDir -Recurse -Force -ErrorAction SilentlyContinue
    Write-Host "Removed $InstallDir"
}
