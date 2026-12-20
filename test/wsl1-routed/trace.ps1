# Address only the newly-created test interface and two private destinations.
param([Parameter(Mandatory)][string]$Adapter)
$ErrorActionPreference = 'Stop'
$nic = Get-NetAdapter -Name $Adapter
if ($nic.InterfaceDescription -notlike 'TAP-Windows*') { throw 'Expected a test TAP interface' }
$idx = $nic.ifIndex
$families = @(
    @{ Local = '192.0.2.2'; Prefix = 30; HostIP = '203.0.113.2'; Bits = 32; Next = '192.0.2.1' },
    @{ Local = '2001:db8:1::2'; Prefix = 64; HostIP = '2001:db8:3::2'; Bits = 128; Next = '2001:db8:1::1' }
)
foreach ($f in $families) {
    New-NetIPAddress -InterfaceIndex $idx -IPAddress $f.Local -PrefixLength $f.Prefix -PolicyStore ActiveStore | Out-Null
}
foreach ($f in $families) {
    $limit = (Get-Date).AddSeconds(30)
    while (!(Get-NetIPAddress -InterfaceIndex $idx -IPAddress $f.Local -ErrorAction SilentlyContinue |
            Where-Object AddressState -eq Preferred)) {
        if ((Get-Date) -gt $limit) { throw "Test address not ready: $($f.Local)" }
        Start-Sleep -Milliseconds 250
    }
    $prefix = "$($f.HostIP)/$($f.Bits)"
    New-NetRoute -InterfaceIndex $idx -DestinationPrefix $prefix -NextHop $f.Next -PolicyStore ActiveStore | Out-Null
    $best = Find-NetRoute -RemoteIPAddress $f.HostIP
    if (!($best | Where-Object { $_.InterfaceIndex -eq $idx -and $_.DestinationPrefix -eq $prefix -and $_.NextHop -eq $f.Next })) {
        throw "Test route unavailable: $prefix"
    }
    Write-Host "Private test route $prefix via $($f.Next)"
}
& "$PSScriptRoot/../wsl1.ps1" -Routed
