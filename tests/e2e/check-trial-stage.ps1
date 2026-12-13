# Use only with a locally built checker and an independently supplied public key.
param([Parameter(Mandatory)][string]$Checker,
      [Parameter(Mandatory)][string]$PackageRoot,
      [Parameter(Mandatory)][string]$BuildId,
      [Parameter(Mandatory)][string]$PublicKey,
      [Parameter(Mandatory)][string]$PrivateParent)
$ErrorActionPreference='Stop'
$checkerPath=(Resolve-Path -LiteralPath $Checker).Path
$folder=(Resolve-Path -LiteralPath $PackageRoot).Path
$base=(Resolve-Path -LiteralPath $PrivateParent).Path
if ($BuildId -cnotmatch '^phase1-[a-f0-9]{12}$' -or $PublicKey -cnotmatch '^[a-f0-9]{64}$') {
    throw 'Invalid test build or trial key'
}
$PSNativeCommandUseErrorActionPreference=$false
function Confirm-Stage([string]$Root, [string]$Destination, [bool]$Expect) {
    & $checkerPath stage $Root $BuildId $PublicKey $Destination
    if (($LASTEXITCODE -eq 0) -ne $Expect) {throw 'Unexpected stage result'}
}
$stage=Join-Path $base $BuildId
if (Test-Path -LiteralPath $stage) { throw 'Choose a fresh test directory' }
& $checkerPath verify $folder $BuildId $PublicKey
if ($LASTEXITCODE) {throw 'Invalid Windows package'}
Confirm-Stage $folder $base $true
$binary=Join-Path $stage 'payload\ZephpaneHost.exe'
if ((Get-Content -LiteralPath (Join-Path $stage 'READY') -First 1) -cne $BuildId) {
    throw 'No valid ready marker'
}
$hash=(Get-FileHash -LiteralPath $binary).Hash
$version= & $binary --version
if ($LASTEXITCODE -or $version -cne "Zephpane $BuildId") { throw 'Incorrect staged version' }
Confirm-Stage $folder $base $false
if ((Get-FileHash -LiteralPath $binary).Hash -cne $hash) {throw 'Existing binary changed'}
$bad=Join-Path $base ('negative-'+[guid]::NewGuid())
$win=Join-Path $bad 'windows'
New-Item -ItemType Directory -Path $win | Out-Null
foreach ($name in 'trial.sig','trial.sha256') {
    Copy-Item -LiteralPath (Join-Path $folder $name) -Destination $bad
}
$zip="Zephpane-$BuildId-win-x64.zip"
Copy-Item -LiteralPath (Join-Path $folder "windows\$zip") -Destination $win
[IO.File]::AppendAllText((Join-Path $win $zip),'corrupt-test-copy')
Confirm-Stage $bad $bad $false
if (Test-Path -LiteralPath (Join-Path $bad $BuildId)) {throw 'Should fail before writing'}
Write-Output "stage=$BuildId overwrite=blocked tamper=blocked host-sha256=$hash"
exit 0
