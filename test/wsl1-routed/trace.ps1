# Address only the newly-created test interface and two private destinations.
param([Parameter(Mandatory)][string]$Adapter)
$ErrorActionPreference = 'Stop'
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or $env:RUNNER_OS -ne 'Windows') {
    throw 'The routed test requires a disposable hosted Windows runner'
}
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

function Test-StandardUser {
    # Give the probe process its own Windows profile, with no admin group
    # membership. Only the parent sets up the lab and removes it afterwards.
    $name = 'MtrLab' + [guid]::NewGuid().ToString('N').Substring(0, 12)
    $stage = Join-Path 'C:\' $name
    $secret = [Convert]::ToBase64String([Security.Cryptography.RandomNumberGenerator]::GetBytes(36))
    $password = ConvertTo-SecureString ($secret + 'aZ1!') -AsPlainText -Force
    $user = New-LocalUser -Name $name -Password $password -AccountExpires (Get-Date).AddMinutes(20)
    try {
        $users = 'S-1-5-32-545'
        if (!(Get-LocalGroupMember -SID $users | Where-Object { $_.SID -eq $user.SID })) {
            Add-LocalGroupMember -SID $users -Member $user
        }
        $credential = [pscredential]::new("$env:COMPUTERNAME\$name", $password)
        New-Item -ItemType Directory -Path "$stage/test/wsl1-routed" -Force | Out-Null
        Copy-Item -Recurse 'bundle' "$stage/bundle"
        Copy-Item "$PSScriptRoot/../wsl1.ps1" "$stage/test/"
        Copy-Item "$PSScriptRoot/probe.sh" "$stage/test/wsl1-routed/"
        $options = @{
            FilePath = "$PSHOME\pwsh.exe"
            ArgumentList = '-NoProfile', '-NonInteractive', '-File', 'test/wsl1.ps1', '-Routed'
            WorkingDirectory = $stage
            Credential = $credential
            RedirectStandardOutput = "$stage/output.txt"
            RedirectStandardError = "$stage/error.txt"
        }
        $test = Start-Process @options -LoadUserProfile -UseNewEnvironment -Wait -PassThru
        (Get-Content -Raw "$stage/output.txt", "$stage/error.txt") -replace "\x00", ""
        if ($test.ExitCode -ne 0) { throw 'Standard Windows user test failed' }
    } finally {
        Remove-LocalUser -SID $user.SID
        $password.Dispose()
        if (Test-Path $stage) { Remove-Item -Recurse -LiteralPath $stage }
    }
}

# The hosted image can filter the ICMP errors even though echo works.
# Show the original policy's effect separately, then allow only expected
# replies from the three lab peers on this test interface.
Write-Host 'Direct helper control with the original firewall policy'
Test-Errors
$rules = @()
try {
    foreach ($f in $families) {
        $v4 = $f.Bits -eq 32
        $protocol = if ($v4) { 'ICMPv4' } else { 'ICMPv6' }
        $transit = if ($v4) { '11:0' } else { '3:0' }
        $refused = if ($v4) { '3:3' } else { '1:4' }
        $router2 = if ($v4) { '198.51.100.2' } else { '2001:db8:2::2' }
        $scope = @{
            Direction = 'Inbound'
            Action = 'Allow'
            InterfaceAlias = $Adapter
            Protocol = $protocol
            LocalAddress = $f.Local
        }
        $rules += New-NetFirewallRule @scope -DisplayName "MTR lab $protocol time exceeded" -IcmpType $transit -RemoteAddress $f.Next,$router2
        $rules += New-NetFirewallRule @scope -DisplayName "MTR lab $protocol port unreachable" -IcmpType $refused -RemoteAddress $f.HostIP
    }
    Write-Host 'Running WSL1 with ICMP errors allowed only on the lab link'
    Test-StandardUser
} finally {
    foreach ($rule in $rules) { $rule | Remove-NetFirewallRule }
    Write-Host "Removed $($rules.Count) lab firewall rules"
}
