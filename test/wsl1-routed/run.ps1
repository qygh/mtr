# Run only in a disposable GitHub-hosted Windows job.
$ErrorActionPreference = 'Stop'
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or $env:RUNNER_OS -ne 'Windows') {
    throw 'The TAP test requires a disposable hosted Windows runner'
}
function Get-VerifiedFile([string]$Url, [string]$File, [string]$Hash) {
    curl.exe -fsSL --retry 3 --max-time 240 -o $File $Url
    if ($LASTEXITCODE -ne 0) { throw "Download failed for $File" }
    $algorithm = if ($Hash.Length -eq 128) { 'SHA512' } else { 'SHA256' }
    if ((Get-FileHash $File -Algorithm $algorithm).Hash -ne $Hash) {
        throw "Checksum mismatch for $File"
    }
    Write-Host "Verified $algorithm for $File"
}

Get-VerifiedFile 'https://github.com/qygh/mtr/releases/download/v0.96-rootless.2/mtr-wsl1-x64.tar.gz' 'release.tar.gz' '96ff2c39109e4f9cf2a2afc14eb63948420d3d6294d5c3cd9dd28524ed81b569'
tar.exe -xzf release.tar.gz
if ($LASTEXITCODE -ne 0) { throw 'Cannot extract the WSL1 release' }
Move-Item mtr-wsl1-x64 bundle
Move-Item network/test-rootfs.tar bundle/
$revision = Get-Content bundle/REVISION
if ($revision -ne 'd9e62b27c6a4228e0924bc43fc5d64bec6ae00a4') { throw 'Unexpected released revision' }
Write-Host "Testing published WSL1 bundle $revision"

Get-VerifiedFile 'https://qemu.weilnetz.de/w64/2026/qemu-w64-setup-20261218.exe' 'qemu.exe' 'ce9e978ccf715a9cb987c7097ce7e99eb60567af771672eb215895943e89e3e0fa86dafa21394cd4dcfcb9b3f796515c43daa3dd1bef8983917bcc0466a6d2c8'
7z.exe x -bd -y -oqemu qemu.exe 'qemu-system-x86_64.exe' '*.dll' 'share/*' | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'Cannot extract QEMU' }
$qemu = (Resolve-Path qemu/qemu-system-x86_64.exe).Path
& $qemu --version
if ($LASTEXITCODE -ne 0) { throw 'QEMU failed to start' }

# This adapter provides only a virtual Ethernet cable. No VPN connection.
Get-VerifiedFile 'https://build.openvpn.net/downloads/releases/OpenVPN-2.6.23-I002-amd64.msi' 'adapter.msi' '31809e97debe44c12be06ed892c2a43e55b67b31cb852827b7ec8f2d6c0b8dc6'
$msi = (Resolve-Path adapter.msi).Path
if ((Get-AuthenticodeSignature $msi).Status -ne 'Valid') { throw 'MSI signature check failed' }
if (Get-NetAdapter | Where-Object InterfaceDescription -like 'TAP-Windows*') {
    throw 'A TAP adapter already exists. Use a fresh runner.'
}
$setup = Start-Process msiexec.exe -ArgumentList '/i', $msi, '/qn', '/norestart', 'ADDLOCAL=Drivers,Drivers.TAPWindows6' -Wait -PassThru
if ($setup.ExitCode -ne 0) { throw "Adapter installation failed with $($setup.ExitCode)" }
try {
    $nic = @(Get-NetAdapter | Where-Object InterfaceDescription -like 'TAP-Windows*')
    if ($nic.Count -ne 1) { throw 'No unique lab interface found' }
    python "$PSScriptRoot/routers.py" $qemu ($nic[0].Name)
    if ($LASTEXITCODE -ne 0) { throw 'WSL1 routed checks failed' }
} finally {
    $cleanup = Start-Process msiexec.exe -ArgumentList '/x', $msi, '/qn', '/norestart' -Wait -PassThru
    if ($cleanup.ExitCode -ne 0) { throw 'TAP removal failed' }
}
