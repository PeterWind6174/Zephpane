param([string]$BuildDir="build/win", [string]$TestRoot="$env:USERPROFILE\ZephpanePhase1",
      [string]$ReleaseRoot="$TestRoot\releases")
$ErrorActionPreference = 'Stop'
Push-Location "$PSScriptRoot\.."
try {
    $id = (Get-Content "$BuildDir/build-id.txt" -Raw).Trim()
    if (!(Test-Path LICENSES/Cargo-dependencies.txt -PathType Leaf)) { throw 'Missing Cargo dependency notices' }
    $out = "$ReleaseRoot\$id"
    if ((Test-Path "$out/device-id.txt") -or (Test-Path "$out/host-last.log")) {
        throw 'Package into a clean release root, separate from live host state'
    }
    New-Item -ItemType Directory -Force "$out\Notices" | Out-Null
    Copy-Item "$BuildDir/ZephpaneHost.exe", "scripts/Start-Host.cmd" $out -Force
    $defaultRules = '# One application ID or executable name per line.'
    if (!(Test-Path "$out/blacklist.txt")) {
        Set-Content -Encoding UTF8 "$out/blacklist.txt" $defaultRules
    } elseif ((Get-Content "$out/blacklist.txt" -Raw).Trim() -cne $defaultRules) {
        throw 'Refusing to ship a local blacklist'
    }
    Copy-Item -Recurse -Force tests/e2e/fixtures $out
    Copy-Item LICENSE,THIRD_PARTY.md,LICENSES/*.txt "$out/Notices" -Force
    Copy-Item "$TestRoot/tools/offline/win-x64-release/LICENSE.md" "$out/Notices/WebRTC.md" -Force
    Copy-Item "$TestRoot/tools/offline/rust/share/doc/rust/COPYRIGHT-library.html" "$out/Notices/Rust-library.html" -Force
    & "$out/ZephpaneHost.exe" --version
    if ($LASTEXITCODE) { throw 'Host package failed to start' }
    $zip="$ReleaseRoot\Zephpane-$id-win-x64.zip"
    Compress-Archive -Path "$out/ZephpaneHost.exe","$out/Notices","$out/fixtures","$out/Start-Host.cmd","$out/blacklist.txt" -DestinationPath $zip -Force
    Get-FileHash $zip
} finally { Pop-Location }
