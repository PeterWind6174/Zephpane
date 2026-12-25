param([string]$BuildDir="build/win", [string]$TestRoot="$env:USERPROFILE\ZephpanePhase1",
      [string]$ReleaseRoot="$TestRoot\releases", [switch]$WithService)
$ErrorActionPreference = 'Stop'
Push-Location "$PSScriptRoot\.."
try {
    $id = (Get-Content "$BuildDir/build-id.txt" -Raw).Trim()
    if (!(Test-Path LICENSES/Cargo-dependencies.txt -PathType Leaf)) { throw 'Missing Cargo dependency notices' }
    $out = "$ReleaseRoot\$id"
    if ($id -cnotmatch '^phase1-[0-9a-f]{12}$') { throw 'Invalid build ID' }
    $zip="$ReleaseRoot\Zephpane-$id-win-x64.zip"
    $installer="$ReleaseRoot\Zephpane-$id-setup-win-x64.zip"
    if ((Test-Path -LiteralPath $out) -or (Test-Path -LiteralPath $zip) -or
        ($WithService -and ((Test-Path -LiteralPath "$ReleaseRoot\ZephpaneSetup-$id.exe") -or
            (Test-Path -LiteralPath "$ReleaseRoot\ZephpaneUninstall-$id.exe") -or
            (Test-Path -LiteralPath $installer) -or
            (Test-Path -LiteralPath "$ReleaseRoot\Zephpane-$id-service-x64")))) {
        throw 'Choose a clean release root. An existing package or state cannot be overwritten.'
    }
    New-Item -ItemType Directory -Force $ReleaseRoot | Out-Null
    New-Item -ItemType Directory $out | Out-Null
    New-Item -ItemType Directory "$out\Notices" | Out-Null
    Copy-Item "$BuildDir/ZephpaneHost.exe", "scripts/Start-Host.cmd" $out -Force
    $defaultRules = '# One application ID or executable name per line.'
    Set-Content -Encoding UTF8 "$out/blacklist.txt" $defaultRules
    Copy-Item LICENSE,THIRD_PARTY.md,LICENSES/*.txt "$out/Notices" -Force
    Copy-Item "$TestRoot/tools/offline/win-x64-release/LICENSE.md" "$out/Notices/WebRTC.md" -Force
    Copy-Item "$TestRoot/tools/offline/rust/share/doc/rust/COPYRIGHT-library.html" "$out/Notices/Rust-library.html" -Force
    $quick = Select-String -Quiet -LiteralPath "$BuildDir/CMakeCache.txt" -Pattern '^ZP_WINDOWS_QUICK:BOOL=ON$'
    if ($quick) {
        & "$PSScriptRoot/deploy-qt-win.ps1" -Destination $out -TestRoot $TestRoot
    }
    # The package must work without the kit on PATH or any import overrides.
    $program = (Resolve-Path "$out/ZephpaneHost.exe").Path
    $checks = @('--version')
    if ($quick) { $checks += '--workspace-smoke' }
    foreach ($argument in $checks) {
        $start = [Diagnostics.ProcessStartInfo]::new($program, $argument)
        $start.UseShellExecute = $false
        $start.CreateNoWindow = $true
        $start.WorkingDirectory = Split-Path $program
        $start.EnvironmentVariables['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
        foreach ($name in 'QT_PLUGIN_PATH','QT_QPA_PLATFORM_PLUGIN_PATH','QML_IMPORT_PATH','QML2_IMPORT_PATH') {
            $start.EnvironmentVariables.Remove($name)
        }
        $test = [Diagnostics.Process]::Start($start)
        if (!$test.WaitForExit(30000)) { $test.Kill(); throw "Host package timeout $argument" }
        if ($test.ExitCode) { throw "Host package failed $argument ($($test.ExitCode))" }
    }
    Compress-Archive -Path "$out\*" -DestinationPath $zip
    Get-FileHash $zip
    if ($WithService) {
        if (!$quick) { throw 'The installed workspace requires the Qt runtime.' }
        $output = (Resolve-Path -LiteralPath $ReleaseRoot).ProviderPath
        $package = & "$PSScriptRoot\package-service.ps1" -BuildDir $BuildDir -Runtime $out -OutputDirectory $output
        $bundle = $package.Bundle
        $verified = & "$bundle\Setup-ZephpaneService.ps1"
        if (!$verified.Verified -or $verified.BuildId -cne $id) { throw 'Invalid Windows installer.' }
        Compress-Archive -Path "$bundle\*" -DestinationPath $installer
        Get-FileHash $installer
        & "$PSScriptRoot\package-setup.ps1" -Archive $installer -BuildId $id -SetupHash $package.SetupHash
        $package
    }
} finally { Pop-Location }
