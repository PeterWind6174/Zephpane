# Offline. Replace every registry command with an in-memory fixture.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$path = Join-Path $PSScriptRoot '..\..\scripts\Manage-ZephpaneService.ps1'
$tokens = $null
$issues = $null
$tree = [System.Management.Automation.Language.Parser]::ParseFile($path, [ref] $tokens, [ref] $issues)
if ($issues.Count) { throw 'Could not parse installation commands.' }
foreach ($fn in 'Get-AppValues','Assert-AppValues','Confirm-AppEntry','Add-AppEntry','Update-AppEntry','Remove-AppEntry') {
    $nodes = @($tree.EndBlock.Statements | Where-Object {
        $_ -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $_.Name -ceq $fn
    })
    if ($nodes.Count -ne 1) { throw "Missing function $fn" }
    . ([scriptblock]::Create($nodes[0].Extent.Text))
}
function Denied([scriptblock] $Code, [string] $Reason) {
    try { & $Code } catch {
        if ($_.Exception.Message -notlike "*$Reason*") { throw }
        return
    }
    throw "Expected refusal: $Reason"
}

$listingPath = 'test-only:listing'
$buildPattern = '^phase1-[0-9a-f]{12}$'
$entries = $null
$failure = ''
$handle = [pscustomobject]@{SubKeyCount=0}
$handle | Add-Member ScriptMethod Dispose {}
$handle | Add-Member ScriptMethod GetValueNames { $script:entries.Keys }
$handle | Add-Member ScriptMethod GetValue { param($Name,$Default,$Options) $script:entries[$Name] }
function Test-Path($LiteralPath) {
    if ($LiteralPath -cne $listingPath) { throw 'Unexpected path' }
    return $null -ne $script:entries
}
function Get-Item($LiteralPath) {
    if (!(Test-Path $LiteralPath)) { throw 'Missing entry' }
    return $script:handle
}
function New-Item($Path,$ErrorAction) {
    if ((Test-Path $Path) -or $ErrorAction -ne 'Stop') { throw 'Occupied' }
    $script:entries = @{}
    return $script:handle
}
function New-ItemProperty($LiteralPath,$Name,$PropertyType,$Value) {
    if (!(Test-Path $LiteralPath) -or ($PropertyType -eq 'DWord') -ne ($Value -is [int])) {
        throw 'Wrong field type'
    }
    if ($Name -eq $script:failure) { throw 'Injected failure' }
    $script:entries.Add($Name,$Value)
}
function Set-ItemProperty($LiteralPath,$Name,$Value) {
    if (!(Test-Path $LiteralPath) -or $Name -notin 'DisplayVersion','DisplayIcon') { throw 'Unexpected change' }
    $script:entries[$Name] = $Value
}
function Remove-Item($LiteralPath) {
    if (!(Test-Path $LiteralPath)) { throw 'Missing entry' }
    $script:entries = $null
}
foreach ($TestInstance in $true,$false) {
    $base = if ($TestInstance) { 'C:\Program Files\ZephpaneTest' } else { 'C:\Program Files\Zephpane' }
    $versions = "$base\versions"
    $initial = 'phase1-aaaaaaaaaaaa'
    $state = [pscustomobject]@{Listing=[guid]::NewGuid().ToString('N'); Current=$initial}
    $failure = 'DisplayIcon'
    Denied { Add-AppEntry $state } 'Injected failure'
    if ($null -ne $entries) { throw 'Incomplete installation not removed.' }
    $failure = ''
    Add-AppEntry $state
    $command = $entries.UninstallString
    if (!$command.Contains(' -NoProfile -File "' + $base + '\Manage-ZephpaneService.ps1" -Action Uninstall -InteractiveUninstall') -or
        $command.EndsWith(' -TestInstance') -ne $TestInstance -or $command.Contains('ExecutionPolicy') -or
        $entries.DisplayName.EndsWith(' (validation)') -ne $TestInstance) { throw 'Wrong uninstall command or edition.' }
    Denied { Add-AppEntry $state } 'Occupied'
    Remove-AppEntry ([pscustomobject]@{Current=$initial})
    Confirm-AppEntry $state
    foreach ($version in 'phase1-bbbbbbbbbbbb',$initial) {
        $state.Current = $version
        Update-AppEntry $state
        if ($entries.DisplayVersion -cne $version -or !$entries.DisplayIcon.Contains("$versions\$version\") -or
            $entries.UninstallString -cne $command) { throw 'Wrong version or command after switch.' }
    }
    $entries.UninstallString = 'foreign'
    Denied { Remove-AppEntry $state } 'UninstallString'
    Denied { Update-AppEntry $state } 'UninstallString'
    $entries.UninstallString = $command
    $entries.ZephpaneInstallId = 'foreign'
    Denied { Remove-AppEntry $state } 'ZephpaneInstallId'
    $entries.ZephpaneInstallId = $state.Listing
    $entries['extension'] = 1
    Denied { Remove-AppEntry $state } 'Unknown installed app fields'
    $entries.Remove('extension')
    $handle.SubKeyCount = 1
    Denied { Remove-AppEntry $state } 'Unexpected subkeys'
    $handle.SubKeyCount = 0
    Remove-AppEntry $state
    Remove-AppEntry $state
    if ($null -ne $entries) { throw 'Registration still present.' }
}
'service-listing: both editions, ownership, interrupted setup, versions and uninstall passed'
