# Windows PowerShell 5.1 / pwsh. No elevation, SCM, registry or real install.
# Only load the named installer functions, never its command dispatcher.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$path = Join-Path $PSScriptRoot '..\..\scripts\Manage-ZephpaneService.ps1'
$tokens = $null
$parseErrors = $null
$source = [System.Management.Automation.Language.Parser]::ParseFile(
    $path, [ref]$tokens, [ref]$parseErrors)
if ($parseErrors.Count) { throw ($parseErrors -join [Environment]::NewLine) }
$functions = @('Assert-PlainPath','Get-ProgramHash','Read-Manifest','Assert-CleanupItem',
    'Confirm-Tree','Install-Version','Get-Image','Write-Receipt','Read-Receipt',
    'Get-RetiringId','Confirm-Version','Confirm-Installation','Invoke-VersionCleanup',
    'Switch-InstalledVersion')
foreach ($node in $source.EndBlock.Statements) {
    if ($node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and
        $node.Name -in $functions) {
        . ([scriptblock]::Create($node.Extent.Text))
    }
}
function Assert-Result($Condition, [string] $Reason) {
    if (!$Condition) { throw "Cleanup check failed: $Reason" }
}
function Assert-Blocked([scriptblock] $Operation, [string] $Reason) {
    try { [void](& $Operation) } catch {
        if ($_.Exception.Message -notlike "*$Reason*") { throw }
        return
    }
    throw "Expected refusal: $Reason"
}

# Service state and ACLs live only in memory. The payload and its hashes are real.
$name = 'ZephpaneTest'
$owner = 'S-1-5-21-100-200-300-1001'
$parameters = 'fixture'
$format = 'org.zephpane.installed/1'
$buildPattern = '^phase1-[0-9a-f]{12}$'
$shaPattern = '^[a-fA-F0-9]{64}$'
$helpers = @('Manage-ZephpaneService.ps1','Uninstall-ZephpaneService.cmd')
$NoStart = $true
$Apply = $false
$busy = $false
$unprotected = $false
function Get-InstalledService {
    return [pscustomobject]@{State='Stopped'; StartName='LocalSystem'; DesktopInteract=$false;
        PathName=(Get-Image $script:activeBuild)}
}
function Get-ItemProperty($LiteralPath) {
    Assert-Result ($LiteralPath -ceq 'fixture') 'unexpected registry request'
    return [pscustomobject]@{OwnerSid=$owner}
}
function Get-CimInstance($ClassName, $Filter) {
    Assert-Result ($ClassName -ceq 'Win32_Process') 'unexpected CIM request'
    if ($script:busy) { [pscustomobject]@{ExecutablePath="$versions\$first\ZephpaneHost.exe"} }
}
function Stop-Managed {}
function Start-Managed { throw 'Unexpected start' }
function Set-Image([string] $Id) { $script:activeBuild = $Id }
function Sync-DesktopEntries($State, [string] $From, [switch] $Remove) {
    Assert-Result (!$Remove -and $State.Current -ceq $script:activeBuild) 'shortcut outside active build'
}
function Get-Acl($LiteralPath) {
    $fixture = [Security.AccessControl.DirectorySecurity]::new()
    $extra = if ($script:unprotected) { '(A;;FA;;;WD)' } else { '' }
    $fixture.SetSecurityDescriptorSddlForm(
        "O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;$owner)$extra")
    return $fixture
}
function New-Sample([string] $Id) {
    $dir = Join-Path $programs $Id
    $lines = @('org.zephpane.service/1', $Id)
    foreach ($file in 'ZephpaneService.exe','ZephpaneHost.exe','qt.conf','Qt6Core.dll',
             'platforms/qwindows.dll','Notices/LICENSE','Notices/THIRD_PARTY.md') {
        $target = Join-Path $dir $file
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
        [IO.File]::WriteAllText($target, "$Id/$file")
        $lines += (Get-ProgramHash $target).ToLowerInvariant() + '  ' + $file
    }
    $manifest = "$dir.sha256"
    [IO.File]::WriteAllLines($manifest, [string[]]$lines, [Text.Encoding]::ASCII)
    return @{Manifest=(Read-Manifest $manifest (Get-ProgramHash $manifest)); Source=$dir}
}
$programs = Join-Path ([IO.Path]::GetTempPath()) ('zephpane-cleanup-' + [guid]::NewGuid().ToString('N'))
$base = Join-Path $programs $name
$versions = Join-Path $base 'versions'
$record = Join-Path $base 'installation.json'
$first, $second, $third, $fourth = 1..4 | ForEach-Object { 'phase1-{0:x12}' -f $_ }
[void](New-Item -ItemType Directory -Path $programs)
try {
    [void][IO.Directory]::CreateDirectory($versions)
    $tools = @{}
    foreach ($helper in $helpers) {
        [IO.File]::WriteAllText("$base\$helper", 'placeholder')
        $tools.Add($helper, (Get-ProgramHash "$base\$helper"))
    }
    $activeBuild = $first
    $entry = Install-Version (New-Sample $first)
    Write-Receipt ([pscustomobject]@{Format=$format; Name=$name; Owner=$owner;
        Current=$first; Previous=''; Versions=@($entry); Tools=[pscustomobject]$tools})
    foreach ($next in $second,$third,$fourth) {
        Switch-InstalledVersion (Read-Receipt) (New-Sample $next)
    }
    $before = Get-ProgramHash $record
    $preview = Invoke-VersionCleanup (Read-Receipt)
    Assert-Result (!$preview.Applied -and $preview.LogicalBytes -gt 0 -and
        ($preview.Superseded -join ',') -ceq "$first,$second") 'wrong preview'
    Assert-Result ((Get-ProgramHash $record) -eq $before) 'preview wrote a receipt'
    $Apply = $true
    $unprotected = $true
    Assert-Blocked { Invoke-VersionCleanup (Read-Receipt) } 'Unexpected access'
    $unprotected = $false
    $busy = $true
    Assert-Blocked { Invoke-VersionCleanup (Read-Receipt) } 'idle'
    $busy = $false
    $other = "$versions\$second\unknown"
    [IO.File]::WriteAllText($other, 'untracked')
    Assert-Blocked { Invoke-VersionCleanup (Read-Receipt) } 'Unowned or modified'
    [IO.File]::Delete($other)
    $qt = "$versions\$second\qt.conf"
    [IO.File]::WriteAllText($qt, 'changed')
    Assert-Blocked { Invoke-VersionCleanup (Read-Receipt) } 'Unowned or modified'
    [IO.File]::WriteAllText($qt, "$second/qt.conf")
    $link = Join-Path $programs 'extra-link'
    [void](New-Item -ItemType HardLink -Path $link -Target $qt)
    Assert-Blocked { Invoke-VersionCleanup (Read-Receipt) } 'Linked installation'
    [IO.File]::Delete($link)
    Assert-Result ((Get-ProgramHash $record) -eq $before) 'refusal changed the receipt'
    Confirm-Installation (Read-Receipt)

    $held = [IO.File]::OpenRead($record)
    try { Assert-Blocked { Invoke-VersionCleanup (Read-Receipt) } 'Cleanup stopped' }
    finally { $held.Dispose() }
    Assert-Result ((Get-ProgramHash $record) -eq $before) 'locked receipt changed'
    Confirm-Installation (Read-Receipt) # A leaked temporary receipt fails this check.

    # Reading the manifest still works, deleting it does not. This exercises
    # a partial cleanup after the payload files have gone.
    $held = [IO.File]::OpenRead("$versions\$first\service.sha256")
    try { Assert-Blocked { Invoke-VersionCleanup (Read-Receipt) } 'Cleanup stopped' }
    finally { $held.Dispose() }
    $saved = Read-Receipt
    Assert-Result ((Get-RetiringId $saved) -ceq $first -and
        !(Test-Path -LiteralPath "$versions\$first\qt.conf")) 'no resumable progress'
    Confirm-Installation $saved
    Switch-InstalledVersion $saved $null
    Assert-Result ((Read-Receipt).Current -ceq $third) 'rollback after interruption'
    $extra = "$versions\$first\foreign"
    [IO.File]::WriteAllText($extra, 'do not remove')
    Assert-Blocked { Invoke-VersionCleanup (Read-Receipt) } 'Unowned or modified'
    Assert-Result ([IO.File]::Exists($extra)) 'unexpected file lost on resume'
    [IO.File]::Delete($extra)
    $done = Invoke-VersionCleanup (Read-Receipt)
    $saved = Read-Receipt
    Confirm-Installation $saved
    Assert-Result ($done.Applied -and $done.Resuming -ceq $first -and
        $saved.Versions.Count -eq 2 -and $saved.Current -ceq $third -and
        $saved.Previous -ceq $fourth -and !(Get-RetiringId $saved)) 'wrong retained builds'
    Switch-InstalledVersion $saved $null
    $again = Invoke-VersionCleanup (Read-Receipt)
    Assert-Result ($again.Current -ceq $fourth -and !$again.LogicalBytes -and
        !$again.Superseded.Count) 'rollback or repeated cleanup failed'
    'service-cleanup: preview, refusals, partial removal, retry and rollback passed'
} finally {
    [IO.Directory]::Delete($programs, $true)
}
