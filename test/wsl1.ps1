# Only import and remove our own disposable WSL1 distribution.
param([switch]$Routed)
$ErrorActionPreference = 'Stop'
$name = 'MtrTest-' + [guid]::NewGuid().ToString('N')
$bundle = (Resolve-Path -Path 'bundle').Path
if ($Routed) {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    if ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Run routed probes as a standard Windows user'
    }
    $homeDir = [Environment]::GetFolderPath('LocalApplicationData')
    if ($homeDir -notlike 'C:\*') { throw 'Expected a Windows profile on C:' }
    $root = Join-Path $homeDir "$name-root"
    $testDir = Join-Path $homeDir $name
} else {
    $root = Join-Path $env:RUNNER_TEMP $name
    $testDir = Join-Path 'C:\' $name
}
$mounted = '/mnt/c/' + $testDir.Substring(3).Replace('\', '/')
$archive = Join-Path $bundle 'test-rootfs.tar'
wsl.exe --import $name $root $archive --version 1
if ($LASTEXITCODE -ne 0) { throw 'WSL1 import failed' }
try {
    $list = (wsl.exe --list --verbose | Out-String).Replace([char]0, ' ').Replace(' ', '')
    if ($LASTEXITCODE -ne 0 -or $list -notmatch "(?m)$name\D+1\s*$") {
        throw "Unable to confirm WSL1 for the test distribution. $list"
    }
    # The runner's workspace may be on a drive that WSL1 does not mount.
    New-Item -Type Directory -Path $testDir | Out-Null
    Copy-Item "$bundle/mtr", "$bundle/mtr-wsl1", "$bundle/mtr-packet-win32.exe" $testDir
    wsl.exe --distribution $name --user root --exec /bin/sh -c 'grep -q " /mnt/c " /proc/mounts || mount -t drvfs C: /mnt/c'
    if ($LASTEXITCODE -ne 0) { throw 'WSL1 cannot mount the Windows system drive' }
    if ($Routed) {
        Copy-Item "$PSScriptRoot/wsl1-routed/probe.sh" $testDir
        $testArgs = @("$mounted/probe.sh", $mounted, $identity.User.Value)
    } else {
        $testArgs = @('/tests/wsl1.sh', $mounted)
    }
    wsl.exe --distribution $name --user tester --exec /bin/sh @testArgs
    if ($LASTEXITCODE -ne 0) { throw 'WSL1 integration checks failed' }
} finally {
    wsl.exe --unregister $name
    if (Test-Path $testDir) { Remove-Item -Recurse -LiteralPath $testDir }
}
