# Generated in the Windows bundle. Running without -Install is read-only.
# Verify the launcher's and this script's hashes against independent build
# output before use. Never infer trust from service.sha256 in a download.
[CmdletBinding()]
param(
    [switch] $Install,
    [switch] $Wizard,
    [switch] $TestInstance,
    [switch] $NoStart,
    [string] $ExpectedOwner
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$build = '@BUILD@'
$manifest = '@MANIFEST@'
$pins = @{
    'Manage-ZephpaneService.ps1' = '@Manage-ZephpaneService.ps1@'
    'Uninstall-ZephpaneService.cmd' = '@Uninstall-ZephpaneService.cmd@'
    'service.sha256' = $manifest
}
if ($build -cnotmatch '^phase1-[0-9a-f]{12}$' -or $manifest -cnotmatch '^[0-9a-f]{64}$') {
    throw 'Run the setup from a trusted packaged build, not the source template.'
}
if (![Environment]::Is64BitProcess -or [Environment]::OSVersion.Platform -ne 'Win32NT' -or
    $PSScriptRoot -notmatch '^[a-z]:\\' -or [IO.DriveInfo]::new($PSScriptRoot.Substring(0,3)).DriveType -ne 'Fixed') {
    throw 'Extract the installer on a local fixed drive and use 64-bit Windows.'
}
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$owner = $identity.User.Value
if ($ExpectedOwner -and $owner -cne $ExpectedOwner) {
    throw 'The Windows account changed. Install with your own account.'
}
$admin = ([Security.Principal.WindowsPrincipal] $identity).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
$manager = Join-Path $PSScriptRoot 'Manage-ZephpaneService.ps1'
$locks = @()
try {
    # Keep the verified tools and manifest read-only through the installation.
    # The manager separately verifies the payload before and after copying it.
    for ($dir = [IO.DirectoryInfo]::new($PSScriptRoot); $dir; $dir = $dir.Parent) {
        if ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Linked setup folder.' }
    }
    if ([IO.File]::GetAttributes($PSCommandPath) -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Linked setup entry.'
    }
    $locks += [IO.File]::OpenRead($PSCommandPath)
    foreach ($name in $pins.Keys) {
        $path = Join-Path $PSScriptRoot $name
        if ([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::ReparsePoint) {
            throw "Linked setup file: $name"
        }
        $file = [IO.File]::OpenRead($path)
        $locks += $file
        $sha = [Security.Cryptography.SHA256]::Create()
        try { $actual = [BitConverter]::ToString($sha.ComputeHash($file)).Replace('-','') }
        finally { $sha.Dispose() }
        if ($actual -ine $pins[$name]) { throw "Wrong or damaged setup file: $name" }
    }
    $check = & $manager -Action Verify -ManifestHash $manifest
    if (!$check.Verified -or $check.BuildId -cne $build -or $check.ManifestHash -ine $manifest) {
        throw 'The verified bundle does not match this installer.'
    }
    if (!$Install) { return $check }
    if ($Wizard -and (!$admin -or $TestInstance -or $NoStart)) { throw 'Run the setup wizard as the installing user.' }
    if ($owner -notmatch '^S-1-5-21-[0-9-]+$') { throw 'Install as the Windows user of this PC.' }
    if (!$admin) {
        # Only the explicit desktop installation opens a Windows consent
        # prompt. Trials and unattended checks never ask for elevation.
        if ($TestInstance -or $NoStart -or $ExpectedOwner -or ![Environment]::UserInteractive) {
            throw 'An administrator terminal is required for this action.'
        }
        $exe = Join-Path ([Environment]::SystemDirectory) 'WindowsPowerShell\v1.0\powershell.exe'
        $argsForSetup = '-NoLogo -NoProfile -File "' + $PSCommandPath + '" -Install -ExpectedOwner ' + $owner
        $child = Start-Process -FilePath $exe -WorkingDirectory ([Environment]::SystemDirectory) -Verb RunAs -Wait -PassThru -ArgumentList $argsForSetup
        if ($child.ExitCode) { throw 'Windows setup did not finish. Use Verify and Status before retrying.' }
        return
    }
    $service = if ($TestInstance) { 'ZephpaneTest' } else { 'Zephpane' }
    $existing = Get-Service -Name $service -ErrorAction SilentlyContinue
    $prefix = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) "$service\versions\"
    foreach ($process in Get-CimInstance Win32_Process -Filter "Name='ZephpaneHost.exe'") {
        if (!$existing -or !$process.ExecutablePath -or
            !$process.ExecutablePath.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
            throw 'Quit the other Zephpane workspace from the tray before installing.'
        }
    }
    $action = if ($existing) { 'Upgrade' } else { 'Install' }
    if ($existing) { $existing.Dispose() }
    $status = & $manager -Action $action -ManifestHash $manifest -VerifiedTools $pins -TestInstance:$TestInstance -NoStart:$NoStart -Wizard:$Wizard
    if ($status.Current -cne $build) { throw 'Unexpected installed build.' }
    if (!$NoStart -and $status.Service -ne 'Running') {
        $status = & $manager -Action Start -TestInstance:$TestInstance
    }
    $status
} finally {
    foreach ($file in $locks) { $file.Dispose() }
}
