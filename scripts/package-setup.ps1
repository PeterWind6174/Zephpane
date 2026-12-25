# Keep the deployment archive immutable. csc.exe ships with Windows 11.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Archive,
    [Parameter(Mandatory)][ValidatePattern('^phase1-[0-9a-f]{12}$')][string]$BuildId,
    [Parameter(Mandatory)][ValidatePattern('^[a-fA-F0-9]{64}$')][string]$SetupHash
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$csc = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
$source = Join-Path $PSScriptRoot '..\endpoints\windows\setup'
$zip = (Resolve-Path -LiteralPath $Archive).ProviderPath
$folder = [IO.Path]::GetDirectoryName($zip)
$output = Join-Path $folder "ZephpaneSetup-$BuildId.exe"
$remove = Join-Path $folder "ZephpaneUninstall-$BuildId.exe"
if ((Test-Path -LiteralPath $output) -or (Test-Path -LiteralPath $remove)) {
    throw 'Installer or uninstaller already exists.'
}
if (!(Test-Path -LiteralPath $csc -PathType Leaf)) { throw 'Windows .NET Framework 4.8 is required to build setup.' }
$hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash
$manager = Join-Path $PSScriptRoot 'Manage-ZephpaneService.ps1'
$managerHash = (Get-FileHash -LiteralPath $manager -Algorithm SHA256).Hash
$text = [IO.File]::ReadAllText("$source\Setup.cs")
$text = $text.Replace('@MANAGER@', $managerHash).Replace('@BUILD@', $BuildId).Replace('@ZIP@', $hash).Replace('@SETUP@', $SetupHash.ToUpperInvariant())
$inputPath = Join-Path $folder ("setup-" + [guid]::NewGuid().ToString('N') + ".cs")
try {
    [IO.File]::WriteAllText($inputPath, $text, [Text.UTF8Encoding]::new($true))
    $common = @('/nologo','/target:winexe','/platform:x64','/optimize+','/checked+','/warn:4','/utf8output',
        '/reference:System.IO.Compression.dll','/reference:System.IO.Compression.FileSystem.dll',
        '/reference:System.Drawing.dll','/reference:System.Windows.Forms.dll',
        "/resource:$source\..\host\Zephpane.ico,brand.ico",
        "/win32icon:$source\..\host\Zephpane.ico","/win32manifest:$source\setup.manifest")
    & $csc @common "/resource:$zip,payload.zip" "/out:$output" $inputPath
    if ($LASTEXITCODE -or !(Test-Path -LiteralPath $output -PathType Leaf)) {
        throw 'Windows Setup compilation failed.'
    }
    # The independent uninstaller has no install payload. It uses exactly the
    # existing receipt checks and service removal routine, only after consent.
    & $csc @common /define:REMOVE_ONLY "/resource:$manager,manager.ps1" "/out:$remove" $inputPath
    if ($LASTEXITCODE -or !(Test-Path -LiteralPath $remove -PathType Leaf)) {
        throw 'Windows uninstaller compilation failed.'
    }
    Get-FileHash $output, $remove
} finally {
    if (Test-Path -LiteralPath $inputPath -PathType Leaf) { [IO.File]::Delete($inputPath) }
}
