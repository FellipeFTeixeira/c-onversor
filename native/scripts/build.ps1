# Configure and build C-onversor (Release with debug info, Ninja, static CRT). Low parallelism on purpose.
# A machine-wide lock serialises builds started from different worktrees (the machine is short on memory).
$ErrorActionPreference = "Stop"
. "$PSScriptRoot\env.ps1"
$root = Resolve-Path "$PSScriptRoot\.."
Set-Location $root

$lockPath = Join-Path $env:LOCALAPPDATA "C-onversor-build.lock"
$lock = $null
$deadline = (Get-Date).AddMinutes(90)
while (-not $lock) {
    try { $lock = [System.IO.File]::Open($lockPath, 'OpenOrCreate', 'ReadWrite', 'None') }
    catch {
        if ((Get-Date) -gt $deadline) { throw "timed out waiting for the build lock $lockPath" }
        Write-Host "another build is running; waiting for $lockPath ..."
        Start-Sleep -Seconds 10
    }
}
try {
    cmake --preset release
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    cmake --build build/release -j 2
    exit $LASTEXITCODE
} finally {
    $lock.Close()
}
