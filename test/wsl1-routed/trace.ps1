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
function Test-Errors {
    # Keep separate from the report and packet checks by using other ports.
    foreach ($f in $families) {
        $version = if ($f.Bits -eq 32) { 4 } else { 6 }
        $cmds = foreach ($ttl in 1..3) {
            "$ttl send-probe ip-$version $($f.HostIP) protocol udp port 56333 ttl $ttl timeout 2"
            "$(10+$ttl) send-probe ip-$version $($f.HostIP) protocol tcp port 56334 ttl $ttl timeout 2"
        }
        Write-Host "IPv$version direct helper replies, UDP tokens 1-3 and TCP 11-13"
        $cmds | & './bundle/mtr-packet-win32.exe'
    }
}

try {
    & "$PSScriptRoot/../wsl1.ps1" -Routed
} catch {
    Write-Host 'Checking the helper directly with the original network policy'
    Test-Errors
    # Confine the comparison to the disposable, unbridged test link and the
    # precise ICMP error types and lab peers. Keep the original test failure.
    $rules = @()
    try {
        $rules += New-NetFirewallRule -DisplayName 'MTR lab ICMPv4 errors' -Direction Inbound -Action Allow -InterfaceAlias $Adapter -Protocol ICMPv4 -IcmpType '11:0','3:3' -LocalAddress '192.0.2.2' -RemoteAddress '192.0.2.1','198.51.100.2','203.0.113.2'
        $rules += New-NetFirewallRule -DisplayName 'MTR lab ICMPv6 errors' -Direction Inbound -Action Allow -InterfaceAlias $Adapter -Protocol ICMPv6 -IcmpType '3:0','1:4' -LocalAddress '2001:db8:1::2' -RemoteAddress '2001:db8:1::1','2001:db8:2::2','2001:db8:3::2'
        Write-Host 'Checking with explicit permission for ICMP errors on the test link'
        Test-Errors
    } finally {
        foreach ($rule in $rules) { $rule | Remove-NetFirewallRule }
    }
    throw
}
