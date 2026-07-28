#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'

$idx = & "$PSScriptRoot\_detect-adapter.ps1"
if ($LASTEXITCODE -ne 0) {
    Write-Host '[FAIL] No connected Ethernet adapter found' -ForegroundColor Red
    exit 1
}

netsh interface ipv4 set address name=$idx source=static address=192.168.199.100 mask=255.255.0.0 | Out-Null
if ($LASTEXITCODE -ne 0) {
    Write-Host "[FAIL] Failed to set static IP on adapter #$idx" -ForegroundColor Red
    exit 1
}

Write-Host "[OK] Static IP set: 192.168.199.100 / 255.255.0.0 (adapter #$idx)" -ForegroundColor Green
exit 0
