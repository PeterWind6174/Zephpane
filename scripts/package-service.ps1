# Assemble an optional service bundle from a matching host build and a
# previously verified app-local Qt runtime. Does not install anything.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $BuildDir,
    [Parameter(Mandatory)][string] $Runtime,
    [Parameter(Mandatory)][string] $OutputDirectory
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$build = (Resolve-Path -LiteralPath $BuildDir).ProviderPath
$kit = (Resolve-Path -LiteralPath $Runtime).ProviderPath
$id = (Get-Content -Raw -LiteralPath "$build\build-id.txt").Trim()
if ($id -cnotmatch '^phase1-[0-9a-f]{12}$') {throw 'Invalid build identifier'}
$bundle = [IO.Path]::GetFullPath((Join-Path $OutputDirectory "Zephpane-$id-service-x64"))
if (Test-Path -LiteralPath $bundle) { throw 'Output exists. Choose a fresh directory.' }
$payload = Join-Path $bundle 'payload'
$files = @{}
foreach ($line in Get-Content -LiteralPath "$PSScriptRoot\qt-windows-6.11.1.sha256") {
    if ($line -cnotmatch '^([0-9a-f]{64})  ([a-zA-Z0-9_+./-]+)$') {throw 'Invalid runtime manifest'}
    $name = $Matches[2]
    $hash = $Matches[1]
    if ((Get-FileHash -LiteralPath "$kit\$name").Hash -ne $hash) {throw "Unverified runtime: $name"}
    $files.Add($name, "$kit\$name")
}
foreach ($name in 'Apache-2.0.txt','Cargo-dependencies.txt','LICENSE',
         'PolyForm-Noncommercial-1.0.0.txt','Rust-library.html','THIRD_PARTY.md','WebRTC.md') {
    $files.Add("Notices/$name", "$kit\Notices\$name")
}
$files.Add('ZephpaneService.exe', "$build\ZephpaneService.exe")
$files.Add('ZephpaneHost.exe', "$build\ZephpaneHost.exe")
$lines = @('org.zephpane.service/1', $id)
foreach ($name in $files.Keys | Sort-Object) {
    $src = Get-Item -LiteralPath $files[$name]
    if ($src.PSIsContainer -or !$src.Length -or $src.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Invalid input: $name"
    }
    $to = Join-Path $payload $name
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($to))
    [IO.File]::Copy($src.FullName, $to, $false)
    $digest = (Get-FileHash -LiteralPath $to).Hash.ToLowerInvariant()
    if ((Get-FileHash -LiteralPath $src.FullName).Hash -ne $digest) {throw "Changed input: $name"}
    $lines += "$digest  $name"
}
# Both executables must report the same build. Never launch a GUI here.
foreach ($name in 'ZephpaneService','ZephpaneHost') {
    $version = & "$payload\$name.exe" --version
    $product = if ($name -eq 'ZephpaneHost') {'Zephpane'} else {$name}
    if ($LASTEXITCODE -or $version -cne "$product $id") {throw "Stale binary: $name"}
}
[IO.File]::WriteAllLines("$bundle\service.sha256", [string[]] $lines, [Text.Encoding]::ASCII)
$hash = (Get-FileHash -LiteralPath "$bundle\service.sha256").Hash.ToLowerInvariant()
foreach ($file in 'Manage-ZephpaneService.ps1','Uninstall-ZephpaneService.cmd') {
    [IO.File]::Copy("$PSScriptRoot\$file", "$bundle\$file", $false)
}
# Bind the setup entry to this build. Its independent digest must reach the
# user via the trusted build output, never a checksum in the same directory.
$setup = [IO.File]::ReadAllText("$PSScriptRoot\Setup-ZephpaneService.ps1")
$setup = $setup.Replace('@BUILD@',$id).Replace('@MANIFEST@',$hash)
foreach ($name in 'Manage-ZephpaneService.ps1','Uninstall-ZephpaneService.cmd') {
    $setup = $setup.Replace("@$name@",(Get-FileHash -LiteralPath "$bundle\$name").Hash)
}
if ($setup -match '@[A-Za-z0-9.-]+@') { throw 'Unresolved installer template.' }
[IO.File]::WriteAllText("$bundle\Setup-ZephpaneService.ps1", $setup, [Text.UTF8Encoding]::new($true))
[IO.File]::Copy("$PSScriptRoot\Install-ZephpaneService.cmd", "$bundle\Install-ZephpaneService.cmd", $false)
[IO.File]::Copy("$PSScriptRoot\windows-install.txt", "$bundle\Read me.txt", $false)
[pscustomobject]@{
    BuildId=$id; Bundle=$bundle; ManifestHash=$hash; Count=$files.Count
    SetupHash=(Get-FileHash -LiteralPath "$bundle\Setup-ZephpaneService.ps1").Hash
    LauncherHash=(Get-FileHash -LiteralPath "$bundle\Install-ZephpaneService.cmd").Hash
}
