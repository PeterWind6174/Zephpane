param([string]$BuildDir="build/win", [string]$TestRoot="$env:USERPROFILE\ZephpanePhase1",
      [string]$ReleaseRoot="$TestRoot\releases")
$ErrorActionPreference = 'Stop'
Push-Location "$PSScriptRoot\.."
try {
    $id = (Get-Content "$BuildDir/build-id.txt" -Raw).Trim()
    if (!(Test-Path LICENSES/Cargo-dependencies.txt -PathType Leaf)) { throw 'Missing Cargo dependency notices' }
    $out = "$ReleaseRoot\$id"
    if ($id -cnotmatch '^phase1-[0-9a-f]{12}$') { throw 'Invalid build ID' }
    $zip="$ReleaseRoot\Zephpane-$id-win-x64.zip"
    if ((Test-Path -LiteralPath $out) -or (Test-Path -LiteralPath $zip)) {
        throw 'Choose a clean release root. An existing package or state cannot be overwritten.'
    }
    New-Item -ItemType Directory -Force $ReleaseRoot | Out-Null
    New-Item -ItemType Directory $out | Out-Null
    New-Item -ItemType Directory "$out\Notices" | Out-Null
    Copy-Item "$BuildDir/ZephpaneHost.exe", "scripts/Start-Host.cmd" $out -Force
    $defaultRules = '# One application ID or executable name per line.'
    Set-Content -Encoding UTF8 "$out/blacklist.txt" $defaultRules
    Copy-Item -Recurse -Force tests/e2e/fixtures $out
    Copy-Item LICENSE,THIRD_PARTY.md,LICENSES/*.txt "$out/Notices" -Force
    Copy-Item "$TestRoot/tools/offline/win-x64-release/LICENSE.md" "$out/Notices/WebRTC.md" -Force
    Copy-Item "$TestRoot/tools/offline/rust/share/doc/rust/COPYRIGHT-library.html" "$out/Notices/Rust-library.html" -Force
    & "$out/ZephpaneHost.exe" --version
    if ($LASTEXITCODE) { throw 'Host package failed to start' }
    Compress-Archive -Path "$out/ZephpaneHost.exe","$out/Notices","$out/fixtures","$out/Start-Host.cmd","$out/blacklist.txt" -DestinationPath $zip
    Get-FileHash $zip
} finally { Pop-Location }
