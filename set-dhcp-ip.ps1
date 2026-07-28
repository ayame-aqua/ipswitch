#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'

$idx = & "$PSScriptRoot\_detect-adapter.ps1"
if ($LASTEXITCODE -ne 0) {
    Write-Host '[FAIL] No connected Ethernet adapter found' -ForegroundColor Red
    exit 1
}

$failed = $false

netsh interface ipv4 set address name=$idx source=dhcp | Out-Null
if ($LASTEXITCODE -ne 0) { $failed = $true }

netsh interface ipv4 set dns name=$idx source=dhcp | Out-Null
if ($LASTEXITCODE -ne 0) { $failed = $true }

if ($failed) {
    Write-Host "[FAIL] Failed to enable DHCP on adapter #$idx" -ForegroundColor Red
    exit 1
}

Write-Host "[OK] DHCP enabled on adapter #$idx" -ForegroundColor Green
exit 0
