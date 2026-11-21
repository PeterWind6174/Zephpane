param([string]$BuildDir="build/win", [string]$TestRoot="$env:USERPROFILE\ZephpanePhase1")
$ErrorActionPreference = 'Stop'
Push-Location "$PSScriptRoot\.."
try {
    $id = (Get-Content "$BuildDir/build-id.txt" -Raw).Trim()
    $out = "$TestRoot\releases\$id"
    New-Item -ItemType Directory -Force "$out\Notices" | Out-Null
    Copy-Item "$BuildDir/ZephpaneHost.exe", "scripts/Start-Host.cmd" $out -Force
    if (!(Test-Path "$out/blacklist.txt")) { Set-Content -Encoding UTF8 "$out/blacklist.txt" '# One application ID or executable name per line.' }
    Copy-Item -Recurse -Force tests/e2e/fixtures $out
    Copy-Item LICENSE,THIRD_PARTY.md,LICENSES/*.txt "$out/Notices" -Force
    Copy-Item "$TestRoot/tools/offline/win-x64-release/LICENSE.md" "$out/Notices/WebRTC.md" -Force
    Copy-Item "$TestRoot/tools/offline/rust/share/doc/rust/COPYRIGHT-library.html" "$out/Notices/Rust-library.html" -Force
    & "$out/ZephpaneHost.exe" --version
    if ($LASTEXITCODE) { throw 'Host package failed to start' }
    $zip="$TestRoot\releases\Zephpane-$id-win-x64.zip"
    Compress-Archive -Path "$out/ZephpaneHost.exe","$out/Notices","$out/fixtures","$out/Start-Host.cmd","$out/blacklist.txt" -DestinationPath $zip -Force
    Get-FileHash $zip
} finally { Pop-Location }
