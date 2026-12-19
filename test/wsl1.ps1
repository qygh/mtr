# Only import and remove our own disposable WSL1 distribution.
$ErrorActionPreference = 'Stop'
$name = 'MtrTest-' + [guid]::NewGuid().ToString('N')
$root = Join-Path $env:RUNNER_TEMP $name
$bundle = (Resolve-Path -Path 'bundle').Path
$drive = $bundle.Substring(0,1).ToLowerInvariant()
$mounted = '/mnt/' + $drive + $bundle.Substring(2).Replace('\','/')
$archive = Join-Path $bundle 'test-rootfs.tar'
wsl.exe --import $name $root $archive --version 1
if ($LASTEXITCODE -ne 0) { throw 'WSL1 import failed' }
try {
    $list = (wsl.exe --list --verbose | Out-String).Replace([char]0, ' ').Replace(' ', '')
    if ($LASTEXITCODE -ne 0 -or $list -notmatch "(?m)$name\D+1\s*$") {
        throw "Unable to confirm WSL1 for the test distribution. $list"
    }
    wsl.exe --distribution $name --user tester --exec /bin/sh /tests/wsl1.sh $mounted
    if ($LASTEXITCODE -ne 0) { throw 'WSL1 integration checks failed' }
} finally {
    wsl.exe --unregister $name
}
