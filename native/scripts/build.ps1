# Configure and build C-onversor (Release with debug info, Ninja, static CRT). Low parallelism on purpose.
$ErrorActionPreference = "Stop"
. "$PSScriptRoot\env.ps1"
$root = Resolve-Path "$PSScriptRoot\.."
Set-Location $root
cmake --preset release
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
cmake --build build/release -j 2
exit $LASTEXITCODE
