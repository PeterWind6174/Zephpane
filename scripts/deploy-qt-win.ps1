# Deployment list from windeployqt 6.11.1, hardened for this specific kit.
# Copy the DLLs and QML imports locally. No installer and no system PATH edit.
param([Parameter(Mandatory)][string]$Destination,
      [Parameter(Mandatory)][string]$TestRoot,
      [string]$Kit=$env:ZP_QT_KIT,
      [string]$Runtime=$env:ZP_VC_RUNTIME,
      [string]$Licenses=$env:ZP_QT_LICENSES)
$ErrorActionPreference = 'Stop'
if (!$Kit) { $Kit = "$TestRoot\tools\Qt\6.11.1\msvc2022_64" }
if (!$Licenses) { $Licenses = "$TestRoot\tools\Qt\Licenses" }
if (!$Runtime) {
    $finder = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = & $finder -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $Runtime = "$vs\VC\Redist\MSVC\14.44.35112\x64\Microsoft.VC143.CRT"
}
$dest = (Resolve-Path -LiteralPath $Destination).Path
$seen = @{}
foreach ($line in Get-Content "$PSScriptRoot\qt-windows-6.11.1.sha256") {
    if ($line -cnotmatch '^([a-f0-9]{64})  ([A-Za-z0-9_./-]+)$') { throw 'Invalid runtime hash entry' }
    $hash = $Matches[1]
    $relative = $Matches[2]
    if ($relative -match '(^|/)(\.{0,2})(/|$)' -or $seen.ContainsKey($relative)) { throw 'Invalid runtime path' }
    $seen[$relative] = $true
    $target = Join-Path $dest $relative
    if (Test-Path -LiteralPath $target) { throw "Refusing to overwrite $relative" }
    New-Item -ItemType Directory -Force (Split-Path $target) | Out-Null
    if ($relative -ceq 'qt.conf') {
        [IO.File]::WriteAllText($target, "[Paths]`nPrefix=.`nPlugins=.`nQmlImports=qml`n", [Text.Encoding]::ASCII)
    } else {
        $from = switch -Regex ($relative) {
            '^Qt6\w+\.dll$' { "$Kit\bin\$relative"; break }
            '^(msvcp140|vcruntime140)(_[12])?\.dll$' { "$Runtime\$relative"; break }
            '^Notices/Qt-LICENSE.txt$' { "$Licenses\LICENSE"; break }
            '^Notices/Qt-Copyright.txt$' { "$Licenses\Copyright.txt"; break }
            '^Notices/qt\w+-6\.11\.1\.cdx\.json$' { "$Kit\sbom\$(Split-Path $relative -Leaf)"; break }
            '^qml/' { "$Kit\$relative"; break }
            '^(iconengines|imageformats|platforms)/' { "$Kit\plugins\$relative"; break }
            default { throw "Unknown Qt runtime module $relative" }
        }
        Copy-Item -LiteralPath $from -Destination $target
    }
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $target).Hash -ne $hash) {
        throw "Runtime hash mismatch for $relative. Check the kit and MSVC redist versions."
    }
}
Write-Output "App-local runtime verified ($($seen.Count) files)"
