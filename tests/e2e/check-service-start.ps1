# Run in Windows PowerShell or pwsh. All status and controls are in memory.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$path = Join-Path $PSScriptRoot '..\..\scripts\Manage-ZephpaneService.ps1'
$tokens = $null
$issues = $null
$tree = [System.Management.Automation.Language.Parser]::ParseFile($path, [ref] $tokens, [ref] $issues)
if ($issues.Count) { throw 'Unable to parse installation commands.' }
$start = @($tree.EndBlock.Statements | Where-Object {
    $_ -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $_.Name -eq 'Start-Managed'
})
if ($start.Count -ne 1) { throw 'Missing Start-Managed.' }
. ([scriptblock]::Create($start[0].Extent.Text))

$name = 'TestOnly'
$parameters = 'TestOnly'
function Get-Service([string] $Name) {
    if ($Name -cne 'TestOnly') { throw 'Unexpected service name.' }
    return $script:mock
}
function Start-Service([string] $Name) {
    if ($Name -cne 'TestOnly' -or $script:mock.Status -ne 'Stopped') { throw 'Unexpected start.' }
    $script:mock.Status = 'Running'
}
function Stop-Service { throw 'Start must never stop an active service.' }
function Get-ItemProperty([string] $LiteralPath) {
    if ($LiteralPath -cne 'TestOnly') { throw 'Unexpected status query.' }
    return $script:state
}
function Start-Sleep([int] $Milliseconds) {
    if ($Milliseconds -ne 100) { throw 'Unexpected wait.' }
}
function Test-Start([string] $Service, [string] $HostState, [int] $ProcessId,
                    [bool] $Manual, [int] $Expected) {
    $script:state = [pscustomobject]@{HostState=$HostState; HostPid=$ProcessId}
    $script:mock = [pscustomobject]@{Status=$Service; CountRequested=0; Released=$false}
    $script:mock | Add-Member ScriptMethod WaitForStatus {
        if ($args[0] -ne $this.Status) { throw 'Wrong wait condition.' }
    }
    $script:mock | Add-Member ScriptMethod ExecuteCommand {
        if ($args.Count -ne 1 -or $args[0] -ne 128) { throw 'Unexpected control or argument.' }
        $this.CountRequested++
        $script:state.HostState = 'Starting'
    }
    $script:mock | Add-Member ScriptMethod Dispose { $this.Released=$true }
    Start-Managed -Reopen:$Manual
    if (!$script:mock.Released -or $script:mock.CountRequested -ne $Expected -or
        $script:mock.Status -ne 'Running') { throw "Start check failed for $Service $HostState." }
}
foreach ($idle in 'Exited','RecoveryLimit','StartFailed') {
    Test-Start Running $idle 0 $true 1
    Test-Start Running $idle 0 $false 0
    Test-Start Running $idle 37 $true 0
    Test-Start Stopped $idle 0 $true 0
}
foreach ($active in 'Waiting','Suspended','Starting','Ready','NotReady','Retry','Recovery','Draining','') {
    Test-Start Running $active 0 $true 0
    Test-Start Running $active 37 $true 0
}
'Start checks passed. No SCM, registration, process or account changes.'
