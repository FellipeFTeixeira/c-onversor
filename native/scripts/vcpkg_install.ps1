. "$PSScriptRoot\env.ps1"
$root = Resolve-Path "$PSScriptRoot\.."
Set-Location $root
& C:\vcpkg\vcpkg.exe install --triplet x64-windows-static-rel --overlay-triplets="$root\triplets" --x-install-root="$root\build\release\vcpkg_installed" --clean-after-build --disable-metrics
exit $LASTEXITCODE
