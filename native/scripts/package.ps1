# Assemble dist\C-onversor from the build output (+ ui\dist when it exists).
param([string]$Build = "")
$ErrorActionPreference = "Stop"
$root = Resolve-Path "$PSScriptRoot\..\.."
if (-not $Build) { $Build = Join-Path $root "native\build\release" }
$dist = Join-Path $root "dist\C-onversor"
foreach ($f in @("c-onversor.exe", "c-onversor-cli.exe")) {
    if (-not (Test-Path (Join-Path $Build $f))) { throw "missing $f in $Build (run native\scripts\build.ps1 first)" }
}
if (Test-Path $dist) { Remove-Item -Recurse -Force $dist }
New-Item -ItemType Directory -Path $dist | Out-Null
Copy-Item (Join-Path $Build "c-onversor.exe") $dist
Copy-Item (Join-Path $Build "c-onversor-cli.exe") $dist
$ui = Join-Path $root "ui\dist"
if (Test-Path (Join-Path $ui "index.html")) {
    Copy-Item $ui (Join-Path $dist "ui") -Recurse
    Write-Host "ui copied from $ui"
} else {
    Write-Host "WARNING: ui\dist\index.html not found; the app will show the 'UI nao encontrada' page"
}
Get-ChildItem $dist | Format-Table Name, Length
