# Detect the first connected physical Ethernet adapter and print its ifIndex.
$ErrorActionPreference = 'Stop'

$candidates = Get-NetAdapter -ErrorAction SilentlyContinue |
    Where-Object {
        $_.Status -eq 'Up' -and
        $_.MediaType -eq '802.3' -and
        -not $_.Virtual
    }

if (-not $candidates) {
    exit 1
}

# Match "Ethernet" or Chinese "以太网" without non-ASCII source characters.
$cnEthernet = -join ([char[]]@(0x4EE5, 0x592A, 0x7F51))
$priority = $candidates | Where-Object {
    ($_.Name -like "*Ethernet*") -or ($_.Name -like "*${cnEthernet}*")
} | Select-Object -First 1

$adapter = if ($priority) { $priority } else { $candidates | Select-Object -First 1 }

Write-Output $adapter.ifIndex
exit 0
