# Run from the logged-in Windows desktop, never as a non-interactive SSH process.
# The normal permission dialog remains in front. This script cannot grant access.
param(
    [Parameter(Mandatory)][string]$HostExe,
    [Parameter(Mandatory)][string]$ProbeExe,
    [Parameter(Mandatory)][string]$RunRoot,
    [Parameter(Mandatory)][ValidatePattern('^[a-f0-9]{6,24}$')][string]$Token,
    [Parameter(Mandatory)][string]$MacAddress,
    [ValidateRange(20, 600)][int]$TimeoutSeconds=240
)
$ErrorActionPreference = 'Stop'
if (!(Get-Process -Name explorer | Where-Object { $_.SessionId -eq (Get-Process -Id $PID).SessionId })) {
    throw 'Start in the interactive desktop'
}
$ep = [Net.IPEndPoint]::Parse($MacAddress)
if (!$ep.Port -or $ep.Address.AddressFamily -ne [Net.Sockets.AddressFamily]::InterNetwork) {
    throw 'Use an IPv4 address with a port'
}
$hostPath = (Resolve-Path -LiteralPath $HostExe).Path
$probePath = (Resolve-Path -LiteralPath $ProbeExe).Path
$run = Join-Path $RunRoot $Token
if (Test-Path -LiteralPath $run) { throw 'Token already used' }
$run = (New-Item -ItemType Directory -Path $run).FullName
Push-Location $run
$probe = $null
$server = $null
try {
    $server = Start-Process -FilePath $hostPath -ArgumentList @("dial@$ep", 'blacklist.txt') -PassThru -WorkingDirectory $run -RedirectStandardOutput "$run\host.log" -RedirectStandardError "$run\host-error.log"
    $probe = Start-Process -FilePath $probePath -ArgumentList $Token -PassThru -WorkingDirectory $run -RedirectStandardOutput "$run\probe.log" -RedirectStandardError "$run\probe-error.log"
    if (!$server.WaitForExit($TimeoutSeconds * 1000)) { throw 'Host timed out' }
    if ($server.ExitCode) { throw "Host returned $($server.ExitCode)" }
    $server.WaitForExit()
} finally {
    if ($server -and !$server.HasExited) { $server.Kill(); $server.WaitForExit() }
    New-Item -ItemType File -Path "stop-$Token.txt" | Out-Null
    if ($probe -and !$probe.WaitForExit(5000)) { $probe.Kill(); $probe.WaitForExit() }
    Pop-Location
}
if ($probe.ExitCode) { throw "Probe returned $($probe.ExitCode)" }
Write-Output "Review $run\host.log and $run\probe.log with check_trial.py"
