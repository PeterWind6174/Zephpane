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
if (Test-Path -LiteralPath $output) { throw 'Installer already exists.' }
if (!(Test-Path -LiteralPath $csc -PathType Leaf)) { throw 'Windows .NET Framework 4.8 is required to build setup.' }
$hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash
$text = [IO.File]::ReadAllText("$source\Setup.cs")
$text = $text.Replace('@BUILD@', $BuildId).Replace('@ZIP@', $hash).Replace('@SETUP@', $SetupHash.ToUpperInvariant())
$inputPath = Join-Path $folder ("setup-" + [guid]::NewGuid().ToString('N') + ".cs")
try {
    [IO.File]::WriteAllText($inputPath, $text, [Text.UTF8Encoding]::new($true))
    & $csc /nologo /target:winexe /platform:x64 /optimize+ /checked+ /warn:4 /utf8output `
        /reference:System.IO.Compression.dll /reference:System.IO.Compression.FileSystem.dll `
        /reference:System.Drawing.dll /reference:System.Windows.Forms.dll `
        "/win32icon:$source\..\host\Zephpane.ico" "/win32manifest:$source\setup.manifest" `
        "/resource:$zip,payload.zip" "/out:$output" $inputPath
    if ($LASTEXITCODE -or !(Test-Path -LiteralPath $output -PathType Leaf)) {
        throw 'Windows Setup compilation failed.'
    }
    Get-FileHash $output -Algorithm SHA256
} finally {
    if (Test-Path -LiteralPath $inputPath -PathType Leaf) { [IO.File]::Delete($inputPath) }
}
