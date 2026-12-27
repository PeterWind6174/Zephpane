# Linux/macOS controllers are never service clients. This local Windows-only
# installer manages exactly one owned service and its versioned program files.
# After upgrades, -Action Cleanup previews superseded builds and logical bytes.
# Repeat with -Apply to remove only those builds. Current and Previous stay.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Verify','Install','Upgrade','Rollback','SelectRollback','Start','Stop','Status','Uninstall','Cleanup')]
    [string] $Action,
    [string] $Bundle = $PSScriptRoot,
    [string] $ManifestHash,
    [string] $RollbackBuild,
    [hashtable] $VerifiedTools,
    [switch] $TestInstance,
    [switch] $NoStart,
    [switch] $Apply,
    [switch] $Wizard,
    [switch] $InteractiveUninstall
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($Apply -and $Action -ne 'Cleanup') { throw '-Apply requires -Action Cleanup.' }
if (![Environment]::Is64BitProcess -or [Environment]::OSVersion.Platform -ne 'Win32NT') {
    throw 'Use 64-bit Windows PowerShell or pwsh.'
}
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$owner = $identity.User.Value
$elevated = ([Security.Principal.WindowsPrincipal] $identity).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
$name = if ($TestInstance) { 'ZephpaneTest' } else { 'Zephpane' }
$programs = [Environment]::GetFolderPath('ProgramFiles')
$base = Join-Path $programs $name
if ($InteractiveUninstall) {
    if ($Action -ne 'Uninstall' -or $PSCommandPath -ine "$base\Manage-ZephpaneService.ps1") {
        throw 'Use the installed uninstall shortcut.'
    }
    if (!$elevated) {
        $arguments = '-NoLogo -NoProfile -File "' + $PSCommandPath + '" -Action Uninstall'
        if ($TestInstance) { $arguments += ' -TestInstance' }
        $p = Start-Process -FilePath "$PSHOME\powershell.exe" -ArgumentList $arguments -Verb RunAs -WorkingDirectory $env:SystemRoot -Wait -PassThru
        if ($p.ExitCode) { Write-Warning 'Uninstall failed. Check installation status before retrying.' }
        exit $p.ExitCode
    }
}
if ($Action -notin 'Status','Verify' -and (!$elevated -or $owner -notmatch '^S-1-5-21-[0-9-]+$')) {
    throw 'Run as the installing Windows user in an elevated terminal.'
}
$versions = Join-Path $base 'versions'
$record = Join-Path $base 'installation.json'
$reg = "HKLM:\SYSTEM\CurrentControlSet\Services\$name"
$parameters = "$reg\Parameters"
$listingPath = "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\org.zephpane.$name"
$helpers = @('Manage-ZephpaneService.ps1', 'Uninstall-ZephpaneService.cmd')
$format = 'org.zephpane.installed/1'
$buildPattern = '^phase1-[0-9a-f]{12}$'
$shaPattern = '^[a-fA-F0-9]{64}$'
if ($Action -eq 'SelectRollback') {
    if ($RollbackBuild -cnotmatch $buildPattern) { throw 'Specify a valid -RollbackBuild.' }
} elseif ($PSBoundParameters.ContainsKey('RollbackBuild')) {
    throw '-RollbackBuild requires -Action SelectRollback.'
}

function Assert-PlainPath([string] $Path, [bool] $Directory) {
    $item = Get-Item -LiteralPath $Path -Force
    if ($item.PSIsContainer -ne $Directory -or $item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Not an ordinary local path: $Path"
    }
}
function Get-ProgramHash([string] $Path) {
    # Get-FileHash may not be exported to Windows PowerShell when cmd.exe
    # inherits PowerShell 7's module path. Do not change the user's paths.
    $file = [IO.File]::OpenRead($Path)
    try {
        $algorithm = [Security.Cryptography.SHA256]::Create()
        try { return [BitConverter]::ToString($algorithm.ComputeHash($file)).Replace('-','') }
        finally { $algorithm.Dispose() }
    } finally { $file.Dispose() }
}
function Read-Manifest([string] $Path, [string] $Hash) {
    Assert-PlainPath $Path $false
    if ($Hash -cnotmatch $shaPattern -or (Get-Item -LiteralPath $Path).Length -gt 262144) {
        throw 'Missing or invalid independently supplied package checksum.'
    }
    $data = [IO.File]::ReadAllBytes($Path)
    $algorithm = [Security.Cryptography.SHA256]::Create()
    try {
        $digest = [BitConverter]::ToString($algorithm.ComputeHash($data)).Replace('-','')
    } finally { $algorithm.Dispose() }
    if ($digest -ne $Hash) { throw 'Service manifest digest mismatch.' }
    $lines = [Text.Encoding]::ASCII.GetString($data).TrimEnd().Split([char]10)
    if ($lines.Length -lt 6 -or $lines[0].TrimEnd() -cne 'org.zephpane.service/1' -or
        $lines[1].TrimEnd() -cnotmatch $buildPattern) { throw 'Bad service manifest.' }
    $files = @{}
    for ($i=2; $i -lt $lines.Length; $i++) {
        if ($lines[$i].TrimEnd() -cnotmatch '^([a-f0-9]{64})  ([A-Za-z0-9_+./-]+)$') {
            throw 'Malformed file record.'
        }
        $relative = $Matches[2]
        $sum = $Matches[1]
        foreach ($part in $relative.Split('/')) {
            if (!$part -or $part.StartsWith('.') -or $part.EndsWith('.') -or
                $part -match '^(NUL|PRN|AUX|CON|COM[0-9]|LPT[0-9])(\.|$)') { throw 'Invalid component.' }
        }
        if ($relative -match '\.(cmd|bat|ps1|vbs|js|com|msi|lnk|sys|scr|exe)$' -and
            $relative -cnotin 'ZephpaneHost.exe','ZephpaneService.exe') {
            throw "Unexpected executable: $relative"
        }
        $files.Add($relative, $sum)
    }
    foreach ($required in 'ZephpaneService.exe','ZephpaneHost.exe','qt.conf','Qt6Core.dll',
             'platforms/qwindows.dll','Notices/LICENSE','Notices/THIRD_PARTY.md') {
        if (!$files.ContainsKey($required)) { throw "Missing file: $required" }
    }
    return [pscustomobject]@{Id=$lines[1].TrimEnd(); Files=$files; Bytes=$data; Hash=$digest}
}
function Assert-CleanupItem($Item, [switch] $Root) {
    # Only the installer-created protected tree is eligible. Never repair
    # permissions or follow links to make a failed cleanup succeed.
    if ($Item.Attributes -band [IO.FileAttributes]::ReparsePoint -or $Item.LinkType) {
        throw "Linked installation entry: $($Item.FullName)"
    }
    $acl = Get-Acl -LiteralPath $Item.FullName
    $sid = [Security.Principal.SecurityIdentifier]
    $admins = @('S-1-5-18','S-1-5-32-544')
    if (($Root -and !$acl.AreAccessRulesProtected) -or $acl.GetOwner($sid).Value -notin $admins) {
        throw "Unprotected installation entry: $($Item.FullName)"
    }
    foreach ($rule in $acl.GetAccessRules($true, $true, $sid)) {
        if ($rule.AccessControlType -eq 'Allow' -and $rule.IdentityReference.Value -notin $admins -and
            ($rule.IdentityReference.Value -ne $owner -or ([int]$rule.FileSystemRights -band (-bnot 0x1200a9)))) {
            throw "Unexpected access to installation entry: $($Item.FullName)"
        }
    }
    if (!$Item.PSIsContainer -or $PSVersionTable.PSVersion -ge [version]'7.2') {
        foreach ($stream in Get-Item -LiteralPath $Item.FullName -Stream '*' -Force) {
            if ($stream.Stream -ne ':$DATA') { throw "Unexpected data stream: $($Item.FullName)" }
        }
    }
}
function Confirm-Tree([string] $Directory, [hashtable] $Files, $Inventory, [switch] $Partial) {
    # No recursion through reparse points. Unknown files also block removal.
    Assert-PlainPath $Directory $true
    if ($Inventory) { Assert-CleanupItem (Get-Item -LiteralPath $Directory -Force) }
    $todo = [Collections.Generic.Stack[string]]::new()
    $todo.Push($Directory)
    $found = 0
    while ($todo.Count) {
        foreach ($file in Get-ChildItem -LiteralPath ($todo.Pop()) -Force) {
            $relative = $file.FullName.Substring($Directory.Length+1).Replace('\','/')
            if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Reparse point: $relative" }
            if ($Inventory) { Assert-CleanupItem $file }
            if ($file.PSIsContainer) {
                $prefix = [System.Management.Automation.WildcardPattern]::Escape($relative)
                if (!($Files.Keys -like "$prefix/*")) {throw "Unknown folder: $relative"}
                $todo.Push($file.FullName)
                if ($Inventory) { $Inventory.Folders.Push($file.FullName) }
            } else {
                if (!$Files.ContainsKey($relative) -or
                    (Get-ProgramHash $file.FullName) -ne $Files[$relative]) {
                    throw "Unowned or modified file: $relative"
                }
                if ($Inventory) {
                    $Inventory.Bytes += $file.Length
                    if ($relative -eq 'service.sha256') { $Inventory.Manifest = $file.FullName }
                    else { $Inventory.Files.Add($file.FullName) }
                }
                $found++
            }
        }
    }
    if (!$Partial -and $found -ne $Files.Count) {throw 'Missing program files.'}
}
function Open-Package {
    $dir = (Resolve-Path -LiteralPath $Bundle).ProviderPath.TrimEnd('\')
    Assert-PlainPath $dir $true
    $manifest = Read-Manifest "$dir\service.sha256" $ManifestHash
    Confirm-Tree "$dir\payload" $manifest.Files
    return @{Manifest=$manifest; Source="$dir\payload"}
}
function Install-Version($Package) {
    $m = $Package.Manifest
    $target = Join-Path $versions $m.Id
    if (Test-Path -LiteralPath $target) {throw 'Existing version. Use Rollback or choose a new build.'}
    [void](New-Item -ItemType Directory -Path $target)
    try {
        foreach ($file in $m.Files.Keys) {
            $to = Join-Path $target $file
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($to))
            [IO.File]::Copy((Join-Path $Package.Source $file), $to, $false)
        }
        Confirm-Tree $target $m.Files
        [IO.File]::WriteAllBytes("$target\service.sha256", $m.Bytes)
        return [pscustomobject]@{Id=$m.Id; Hash=$m.Hash}
    } catch {
        [IO.Directory]::Delete($target, $true)
        throw
    }
}
function Get-InstalledService {
    Get-CimInstance Win32_Service -Filter "Name='$name'"
}
function Get-Image([string] $Id) {
    if ($Id -cnotmatch $buildPattern) { throw 'Bad installed build identifier.' }
    return ('"{0}\{1}\ZephpaneService.exe"' -f $versions,$Id)
}
function Write-Receipt($State) {
    $temp = "$base\receipt-$([guid]::NewGuid().ToString('N')).tmp"
    $encoding = [Text.Encoding]::UTF8
    [byte[]]$data = $encoding.GetPreamble() + $encoding.GetBytes(($State | ConvertTo-Json -Depth 6))
    $stream = [IO.File]::Open($temp, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write)
    try {
        try {
            $stream.Write($data, 0, $data.Length)
            $stream.Flush($true)
        } finally { $stream.Dispose() }
        if ([IO.File]::Exists($record)) {
            [IO.File]::Replace($temp, $record, "$temp.bak")
            [IO.File]::Delete("$temp.bak")
        }
        else { [IO.File]::Move($temp, $record) }
    } catch {
        # A locked receipt must not leave a temp file blocking the next
        # validation. Only our exclusive CreateNew can reach this handler.
        if ([IO.File]::Exists($temp)) {
            Assert-PlainPath $temp $false
            if (!(Get-Item -LiteralPath $temp -Force).LinkType) { [IO.File]::Delete($temp) }
        }
        throw
    }
}

function Read-Receipt {
    Assert-PlainPath $base $true
    Assert-PlainPath $versions $true
    Assert-PlainPath $record $false
    $state = Get-Content -LiteralPath $record -Raw | ConvertFrom-Json
    if ($state.Format -cne $format -or $state.Name -cne $name -or $state.Owner -cne $owner -or
        $state.Current -cnotmatch $buildPattern -or !$state.Versions.Count) {
        throw 'Refusing to change an unrecognized installation or a different account.'
    }
    $service = Get-InstalledService
    if (!$service -or $service.PathName -ine (Get-Image $state.Current) -or
        $service.StartName -ne 'LocalSystem' -or $service.DesktopInteract -or
        (Get-ItemProperty -LiteralPath $parameters).OwnerSid -cne $owner) {
        throw 'Unexpected service identity, image or owner.'
    }
    return $state
}
function Get-RetiringId($State) {
    $property = $State.PSObject.Properties['Retiring']
    if (!$property) { return '' }
    $id = $property.Value
    if ($id -isnot [string] -or $id -cnotmatch $buildPattern -or
        $id -in @($State.Current,$State.Previous)) { throw 'Invalid cleanup transaction.' }
    return $id
}
function Confirm-Version($Version, [switch] $Collect, [switch] $Partial) {
    $id = $Version.Id
    if ($id -isnot [string] -or $id -cnotmatch $buildPattern -or
        $Version.Hash -isnot [string] -or $Version.Hash -cnotmatch $shaPattern) {
        throw 'Invalid installed version.'
    }
    $folder = Join-Path $versions $id
    $inventory = $null
    if ($Collect -or $Partial) {
        $inventory = [pscustomobject]@{
            Id=$id; Hash=$Version.Hash; Bytes=[long]0; Manifest=''
            Files=[Collections.Generic.List[string]]::new()
            Folders=[Collections.Generic.Stack[string]]::new()
        }
    }
    # The manifest is always removed last. A recorded in-progress build
    # without its manifest can only be absent or a completely empty folder.
    if (!$Partial -or (Test-Path -LiteralPath $folder)) {
        Assert-PlainPath $folder $true
        $files = @{}
        if (!$Partial -or (Test-Path -LiteralPath "$folder\service.sha256")) {
            $m = Read-Manifest "$folder\service.sha256" $Version.Hash
            if ($m.Id -cne $id) {throw 'Receipt and installation disagree.'}
            $files = $m.Files
            $files.Add('service.sha256', $Version.Hash)
        }
        Confirm-Tree $folder $files $inventory -Partial:$Partial
    }
    if ($Collect) { return $inventory }
}
function Confirm-Installation($State, [switch] $Cleanup) {
    $retiring = Get-RetiringId $State
    $preferred = $State.PSObject.Properties['StableBuild']
    if ($preferred -and ($preferred.Value -isnot [string] -or
        $preferred.Value -cnotmatch $buildPattern -or
        $preferred.Value -cnotin @($State.Current, $State.Previous))) {
        throw 'Cannot identify the selected stable build.'
    }
    if ($Cleanup -or $retiring) {
        if ($State.Versions.Count -gt 1 -and ($State.Previous -isnot [string] -or
            $State.Previous -cnotmatch $buildPattern -or $State.Previous -ceq $State.Current)) {
            throw 'Cannot identify the rollback version.'
        }
        Assert-PlainPath $programs $true
        Assert-CleanupItem (Get-Item -LiteralPath $base -Force) -Root
        Assert-CleanupItem (Get-Item -LiteralPath $record -Force)
        Assert-CleanupItem (Get-Item -LiteralPath $versions -Force)
    }
    $allowed = @('versions','installation.json') + $helpers
    foreach ($entry in Get-ChildItem -LiteralPath $base -Force) {
        if ($entry.Name -cnotin $allowed -or $entry.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Unexpected entry in installation root: $($entry.Name)"
        }
    }
    foreach ($file in $helpers) {
        Assert-PlainPath "$base\$file" $false
        if ((Get-ProgramHash "$base\$file") -ne $State.Tools.$file) {
            throw 'Installer files have changed.'
        }
    }
    $known = @{}
    foreach ($version in $State.Versions) {
        $id = $version.Id
        $known.Add($id, $true)
        $collect = $Cleanup -and $id -notin @($State.Current,$State.Previous)
        Confirm-Version $version -Collect:$collect -Partial:($id -ceq $retiring)
    }
    foreach ($entry in Get-ChildItem -LiteralPath $versions -Force) {
        if (!$known.ContainsKey($entry.Name) -or !$entry.PSIsContainer -or
            $entry.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Unowned version: $($entry.Name)"
        }
    }
    if ($retiring -and !$known.ContainsKey($retiring)) { throw 'Unrecognized cleanup transaction.' }
    if (!$known.ContainsKey($State.Current) -or
        ($State.Previous -and !$known.ContainsKey($State.Previous))) {throw 'Unknown active or previous build.'}
}
function Select-RollbackBuild($State, [string] $Id) {
    # The caller has verified all installation files and holds the installer
    # mutex. Do not stop the live workspace or run any selected executable.
    if ((Get-RetiringId $State) -ceq $Id -or $Id -cnotmatch $buildPattern -or $Id -ceq $State.Current -or
        @($State.Versions | Where-Object { $_.Id -ceq $Id }).Count -ne 1) {
        throw 'Select one intact installed build other than the running version.'
    }
    if ($State.Previous -cne $Id -or !$State.PSObject.Properties['StableBuild'] -or
        $State.StableBuild -cne $Id) {
        $State.Previous = $Id
        $State | Add-Member -NotePropertyName StableBuild -NotePropertyValue $Id -Force
        Write-Receipt $State
    }
}
function Invoke-VersionCleanup($State) {
    # Finish preflight for the whole installation before writing anything.
    $plan = @(Confirm-Installation $State -Cleanup)
    $pending = Get-RetiringId $State
    if ($pending) {
        $plan = @($plan | Where-Object { $_.Id -ceq $pending }) +
                @($plan | Where-Object { $_.Id -cne $pending })
    }
    $report = [pscustomobject]@{
        Name=$name; Current=$State.Current; Previous=$State.Previous; Resuming=$pending
        Superseded=@($plan | ForEach-Object { $_.Id }); LogicalBytes=[long]0
        Applied=[bool]$Apply
    }
    foreach ($item in $plan) { $report.LogicalBytes += $item.Bytes }
    if (!$Apply) { return $report }

    foreach ($item in $plan) {
        $id = $item.Id
        $folder = Join-Path $versions $id
        foreach ($p in Get-CimInstance Win32_Process -Filter "Name='ZephpaneHost.exe' OR Name='ZephpaneService.exe'") {
            if (!$p.ExecutablePath -or $p.ExecutablePath.StartsWith("$folder\", [StringComparison]::OrdinalIgnoreCase)) {
                throw "Cannot confirm that $id is idle. No process was stopped."
            }
        }
        try {
            # Keep the original hash in Versions until the last empty directory
            # is gone. A crash leaves at most one non-runnable build to resume.
            if (!$pending) {
                Add-Member -InputObject $State -NotePropertyName Retiring -NotePropertyValue $id
                Write-Receipt $State
            }
            $State = Read-Receipt
            $entry = @($State.Versions | Where-Object { $_.Id -ceq $id })
            if ((Get-RetiringId $State) -cne $id -or $entry.Count -ne 1 -or
                $entry[0].Hash -ne $item.Hash -or $State.Current -cne $report.Current -or
                $State.Previous -cne $report.Previous) { throw 'Installation changed during cleanup.' }
            $checked = Confirm-Version $entry[0] -Collect -Partial:([bool]$pending)
            foreach ($file in $checked.Files) { [IO.File]::Delete($file) }
            foreach ($dir in $checked.Folders) { [IO.Directory]::Delete($dir, $false) }
            if ($checked.Manifest) { [IO.File]::Delete($checked.Manifest) }
            if (Test-Path -LiteralPath $folder) { [IO.Directory]::Delete($folder, $false) }
            $State.Versions = @($State.Versions | Where-Object { $_.Id -cne $id })
            $State.PSObject.Properties.Remove('Retiring')
            Write-Receipt $State
            $pending = ''
        } catch {
            throw "Cleanup stopped at $id. Resolve the error and retry Cleanup -Apply. $($_.Exception.Message)"
        }
    }
    return $report
}
function Start-Managed {
    param([switch] $Reopen)
    $svc = Get-Service -Name $name
    try {
        if ($svc.Status -ne 'Running') {
            Start-Service -Name $name
            $svc.WaitForStatus('Running', [TimeSpan]::FromSeconds(18))
            return
        }
        if (!$Reopen) { return }
        # Start is also the local operator's explicit way back after Quit.
        # Never stop a live workspace or queue a request for a future logon.
        $idle = @('Exited','RecoveryLimit','StartFailed')
        $snapshot = Get-ItemProperty -LiteralPath $parameters
        if ($snapshot.PSObject.Properties['HostState'] -and $snapshot.HostState -in $idle -and
            $snapshot.PSObject.Properties['HostPid'] -and $snapshot.HostPid -eq 0) {
            $svc.ExecuteCommand(128)
            $timer = [Diagnostics.Stopwatch]::StartNew()
            do {
                Start-Sleep -Milliseconds 100
                $status = Get-ItemProperty -LiteralPath $parameters
                if ($status.HostState -notin $idle) { return }
            } while ($timer.ElapsedMilliseconds -lt 5000)
            throw 'Workspace is still stopped. Check the installed version and Windows sign-in state.'
        }
    } finally { $svc.Dispose() }
}
function Stop-Managed {
    $svc = Get-Service -Name $name
    try {
        if ($svc.Status -ne 'Stopped') { Stop-Service -Name $name }
        $svc.WaitForStatus('Stopped', [TimeSpan]::FromSeconds(20))
    } finally { $svc.Dispose() }
    # The SCM can report Stopped just before the last image is released.
    # Wait only for this installation. Never terminate an interactive app.
    $wait = [Diagnostics.Stopwatch]::StartNew()
    do {
        $draining = $false
        foreach ($p in Get-CimInstance Win32_Process -Filter "Name='ZephpaneHost.exe' OR Name='ZephpaneService.exe'") {
            if ($p.ExecutablePath -and $p.ExecutablePath.StartsWith("$base\", [StringComparison]::OrdinalIgnoreCase)) {
                $draining = $true
                break
            }
        }
        if (!$draining) { return }
        Start-Sleep -Milliseconds 200
    } while ($wait.ElapsedMilliseconds -lt 4500)
    throw 'The previous Zephpane workspace has not exited. Quit Zephpane from the tray and retry.'
}
function Remove-Registration($State = $null) {
    if ($State -and $State.PSObject.Properties['Listing'] -and (Test-Path -LiteralPath $listingPath)) {
        Confirm-AppEntry $State
    }
    Stop-Managed
    $svc = Get-InstalledService
    $wasListed = $State -and $State.PSObject.Properties['Listing'] -and (Test-Path -LiteralPath $listingPath)
    if ($wasListed) { Remove-AppEntry $State }
    try {
        if ($wasListed) { Sync-DesktopEntries $State $State.Current -Remove }
        if (!$svc -or (Invoke-CimMethod -InputObject $svc -MethodName Delete).ReturnValue -ne 0) {
            throw 'SCM could not remove the service.'
        }
    } catch {
        if ($wasListed -and (Get-InstalledService)) {
            Add-AppEntry $State
            Sync-DesktopEntries $State $State.Current
        }
        throw
    }
    for ($i=0; $i -lt 60; $i++) {
        if (!(Test-Path -LiteralPath $reg) -and !(Get-InstalledService)) {return}
        Start-Sleep -Milliseconds 150
    }
    throw 'Service is pending deletion. Close Services consoles and verify before removing files.'
}
function Set-Image([string] $Id) {
    $svc = Get-InstalledService
    if (!$svc -or $svc.State -ne 'Stopped') {throw 'Stop the installed service before changing versions.'}
    $target = Get-Image $Id
    $result = Invoke-CimMethod -InputObject $svc -MethodName Change -Arguments @{PathName=$target}
    if ($result.ReturnValue -or (Get-InstalledService).PathName -ine $target) {
        throw 'SCM failed to set the version path.'
    }
}
# The Windows "Installed apps" entry uses one fixed key per flavor. The
# protected receipt records its random ownership marker. Older installations
# without a marker never acquire or delete a key during maintenance.
function Get-AppValues($State) {
    if ($State.Listing -isnot [string] -or $State.Listing -cnotmatch '^[0-9a-f]{32}$' -or $State.Current -cnotmatch $buildPattern) {
        throw 'Invalid installed app receipt.'
    }
    $engine = Join-Path ([Environment]::SystemDirectory) 'WindowsPowerShell\v1.0\powershell.exe'
    $command = '"{0}" -NoLogo -NoProfile -File "{1}\Manage-ZephpaneService.ps1" -Action Uninstall -InteractiveUninstall' -f $engine,$base
    if ($TestInstance) { $command += ' -TestInstance' }
    $label = if ($TestInstance) { 'Zephpane (validation)' } else { 'Zephpane' }
    return [ordered]@{
        ZephpaneInstallId=$State.Listing; DisplayName=$label; Publisher='Zephpane'
        InstallLocation=$base; UninstallString=$command; NoModify=1; NoRepair=1
        DisplayVersion=$State.Current; DisplayIcon=('"{0}\{1}\ZephpaneHost.exe",0' -f $versions,$State.Current)
    }
}
function Assert-AppValues($Values,$Actual,[switch] $ChangingVersion) {
    if ($Actual.Count -ne $Values.Count) { throw 'Unknown installed app fields.' }
    foreach ($field in $Values.Keys) {
        if (!$Actual.Contains($field)) { throw 'Incomplete installed app entry.' }
        if ($ChangingVersion -and $field -in 'DisplayIcon','DisplayVersion') { continue }
        if (($Actual[$field] -isnot [string] -and $Actual[$field] -isnot [int]) -or
            $Actual[$field].GetType() -ne $Values[$field].GetType() -or
            $Actual[$field] -cne $Values[$field]) { throw "Unexpected installed app field: $field" }
    }
}
function Confirm-AppEntry($State,[switch] $ChangingVersion) {
    $values = Get-AppValues $State
    $item = Get-Item -LiteralPath $listingPath
    try {
        if ($item.SubKeyCount) { throw 'Unexpected subkeys in installed app entry.' }
        $actual = @{}
        foreach ($field in $item.GetValueNames()) {
            $actual[$field] = $item.GetValue($field,$null,[Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        }
        Assert-AppValues $values $actual -ChangingVersion:$ChangingVersion
    } finally { $item.Dispose() }
}
function Add-AppEntry($State) {
    $values = Get-AppValues $State
    # Never take over an existing uninstall entry, even one with our name.
    $newKey = New-Item -Path $listingPath -ErrorAction Stop
    $newKey.Dispose()
    try {
        foreach ($field in $values.Keys) {
            $kind = if ($values[$field] -is [int]) { 'DWord' } else { 'String' }
            [void](New-ItemProperty -LiteralPath $listingPath -Name $field -PropertyType $kind -Value $values[$field])
        }
        Confirm-AppEntry $State
    } catch {
        Remove-Item -LiteralPath $listingPath
        throw
    }
}
function Update-AppEntry($State) {
    Confirm-AppEntry $State -ChangingVersion
    $values = Get-AppValues $State
    foreach ($field in 'DisplayIcon','DisplayVersion') {
        Set-ItemProperty -LiteralPath $listingPath -Name $field -Value $values[$field]
    }
    Confirm-AppEntry $State
}
function Remove-AppEntry($State) {
    if (!$State.PSObject.Properties['Listing'] -or !(Test-Path -LiteralPath $listingPath)) { return }
    Confirm-AppEntry $State
    Remove-Item -LiteralPath $listingPath
}
# The installation receipt owns two program-specific rules and the visible
# Start menu entry. Keep these out of optional test instances and old installs.
function Sync-DesktopEntries($State, [string] $From, [switch] $Remove) {
    if ($TestInstance -or !$State.PSObject.Properties['DesktopEntries'] -or
        $State.DesktopEntries -ne 1) { return }
    if ($State.Listing -cnotmatch '^[0-9a-f]{32}$' -or
        $State.Current -cnotmatch $buildPattern -or ($From -and $From -cnotmatch $buildPattern)) {
        throw 'Invalid desktop entry receipt.'
    }
    $program = "$versions\$($State.Current)\ZephpaneHost.exe"
    $marker = "org.zephpane.$($State.Listing)"
    foreach ($protocol in 'TCP','UDP') {
        $ruleId = "$marker.LAN.$protocol"
        $rule = Get-NetFirewallRule -Name $ruleId -PolicyStore PersistentStore -ErrorAction SilentlyContinue
        if ($rule -and ($rule.Group -cne $marker -or $rule.Direction -ne 'Inbound' -or $rule.Action -ne 'Allow')) {
            Write-Warning "A different firewall rule uses $ruleId. It was left unchanged."
            continue
        }
        if ($Remove) {
            if ($rule) { Remove-NetFirewallRule -Name $ruleId -PolicyStore PersistentStore }
        } elseif ($rule) {
            # Preserve an explicit user decision to disable a rule.
            Set-NetFirewallRule -Name $ruleId -PolicyStore PersistentStore -Profile Private,Public -Program $program -RemoteAddress LocalSubnet
        } else {
            [void](New-NetFirewallRule -Name $ruleId -DisplayName "Zephpane LAN ($protocol)" -Group $marker -PolicyStore PersistentStore -Program $program -Direction Inbound -Protocol $protocol -Profile Private,Public -RemoteAddress LocalSubnet -Action Allow)
        }
    }

    $menu = [Environment]::GetFolderPath('CommonPrograms')
    if (!$menu) { return }
    try {
        Assert-PlainPath $menu $true
        $path = Join-Path $menu 'Zephpane.lnk'
        $exists = Test-Path -LiteralPath $path
        if ($exists) {
            Assert-PlainPath $path $false
            if ((Get-Item -LiteralPath $path -Force).LinkType) { return }
        } elseif ($Remove) { return }
        $shell = New-Object -ComObject WScript.Shell
        $link = $shell.CreateShortcut($path)
        if ($exists -and ($link.Arguments -or !$From -or
            $link.TargetPath -notin @("$versions\$From\ZephpaneHost.exe", $program))) {
            Write-Warning 'An unrelated Start menu shortcut was left unchanged.'
            return
        }
        if ($Remove) { [IO.File]::Delete($path); return }
        $link.TargetPath = $program
        $link.WorkingDirectory = Split-Path $program
        $link.IconLocation = "$program,0"
        $link.Description = 'Zephpane'
        $link.Save()
    } catch {
        Write-Warning "Open Zephpane from the notification area. Start menu update failed: $_"
    }
}
function Add-Installation($Package) {
    if (Test-Path -LiteralPath $listingPath) { throw 'Installed app entry already exists. No changes.' }
    $listed = $false
    if ((Test-Path -LiteralPath $base) -or (Test-Path -LiteralPath $reg) -or (Get-InstalledService)) {
        throw 'Installation or service already exists. No files changed.'
    }
    Assert-PlainPath $programs $true
    $created = $false
    [void](New-Item -ItemType Directory -Path $base)
    try {
        # Administrators and SYSTEM write binaries. The installing user only
        # reads and executes. No ACLs outside this new directory are altered.
        $acl = [Security.AccessControl.DirectorySecurity]::new()
        $acl.SetSecurityDescriptorSddlForm("O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;$owner)")
        Set-Acl -LiteralPath $base -AclObject $acl
        [void](New-Item -ItemType Directory -Path $versions)
        $entry = Install-Version $Package
        $tools = @{}
        foreach ($file in $helpers) {
            Assert-PlainPath "$PSScriptRoot\$file" $false
            [IO.File]::Copy("$PSScriptRoot\$file", "$base\$file", $false)
            $tools[$file] = (Get-ProgramHash "$base\$file")
        }
        $state = [pscustomobject]@{Format=$format; Name=$name; Owner=$owner; Current=$entry.Id;
            Previous=''; Versions=@($entry); Tools=[pscustomobject]$tools; Listing=[guid]::NewGuid().ToString('N')}
        if (!$TestInstance) { Add-Member -InputObject $state -NotePropertyName DesktopEntries -NotePropertyValue 1 }
        Write-Receipt $state
        Confirm-Installation $state
        $startMode = if ($TestInstance) {'Manual'} else {'Automatic'}
        $display = if ($TestInstance) {'Zephpane (validation)'} else {'Zephpane'}
        $svc = New-Service -Name $name -DisplayName $display -StartupType $startMode -BinaryPathName (Get-Image $entry.Id) -Description 'Starts Zephpane for this computer and its paired devices.'
        $created = $true
        $svc.Dispose()
        [void](New-Item -Path $parameters)
        [void](New-ItemProperty -Path $parameters -Name 'OwnerSid' -Value $owner -PropertyType String)
        [void](Read-Receipt)
        Add-AppEntry $state
        $listed = $true
        Sync-DesktopEntries $state ''
        if (!$NoStart) { Start-Managed }
    } catch {
        if ($listed) {
            Sync-DesktopEntries $state $state.Current -Remove
            Remove-AppEntry $state
        }
        if ($created) { Remove-Registration }
        if (!(Get-InstalledService) -and !(Test-Path -LiteralPath $reg)) {
            [IO.Directory]::Delete($base, $true)
        }
        throw
    }
}

function Write-ToolSet($State, $Images, $Hashes) {
    foreach ($file in $helpers) {
        $target = Join-Path $base $file
        Assert-PlainPath $target $false
        if ((Get-ProgramHash $target) -ieq $Hashes.$file) { continue }
        $temp = "$base\tool-$([guid]::NewGuid().ToString('N')).tmp"
        $stream = [IO.File]::Open($temp, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write)
        try {
            try {
                $bytes = $Images[$file]
                $stream.Write($bytes, 0, $bytes.Length)
                $stream.Flush($true)
            } finally { $stream.Dispose() }
            if ((Get-ProgramHash $temp) -ine $Hashes.$file) { throw "Changed setup file: $file" }
            [IO.File]::Replace($temp, $target, "$temp.bak")
            if ((Get-ProgramHash $target) -ine $Hashes.$file) { throw "Failed to install: $file" }
        } finally {
            [IO.File]::Delete($temp)
            [IO.File]::Delete("$temp.bak")
        }
    }
    $State.Tools = $Hashes
    Write-Receipt $State
}
function Invoke-WithSetupTools($State, $Pins, [scriptblock] $Operation, $ToolRoot = $PSScriptRoot) {
    # Only the package's verified launcher pins and locks both helpers.
    # A payload manifest alone never authorizes copying sibling scripts.
    if (!$Pins -or $ToolRoot -ieq $base) { & $Operation; return }
    $old = $State.Tools
    $prior = @{}
    $images = @{}
    $hashes = @{}
    $changed = $false
    foreach ($file in $helpers) {
        $source = Join-Path $ToolRoot $file
        Assert-PlainPath $source $false
        if ($Pins[$file] -isnot [string] -or $Pins[$file] -cnotmatch $shaPattern -or
            (Get-ProgramHash $source) -ine $Pins[$file]) { throw "Invalid setup tool: $file" }
        $hashes[$file] = $Pins[$file]
        $images[$file] = [IO.File]::ReadAllBytes($source)
        $prior[$file] = [IO.File]::ReadAllBytes("$base\$file")
        if ($old.$file -ine $Pins[$file]) { $changed = $true }
    }
    if (!$changed) { & $Operation; return }
    try {
        Write-ToolSet $State $images ([pscustomobject]$hashes)
        & $Operation
    } catch {
        $originalFailure = $_
        Write-ToolSet $State $prior $old
        throw $originalFailure
    }
}
function Wait-UpdatedWorkspace([string]$Target, [bool]$ExpectWorkspace) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $expected = Join-Path $versions "$Target\ZephpaneHost.exe"
    do {
        $status = Get-ItemProperty -LiteralPath $parameters -ErrorAction SilentlyContinue
        if ($null -ne $status -and $status.PSObject.Properties['HostState']) {
            if ($status.HostState -in @('Ready','Suspended') -and
                $status.PSObject.Properties['HostPid'] -and $status.HostPid -gt 0) {
                $hostProcess = Get-Process -Id $status.HostPid -ErrorAction SilentlyContinue
                if ($hostProcess -and $hostProcess.Path -ieq $expected) { return }
            }
            if (!$ExpectWorkspace -and $status.HostState -eq 'Waiting' -and
                $watch.ElapsedMilliseconds -gt 1200) { return }
            if ($status.HostState -in @('RecoveryLimit','StartFailed','NotReady')) { break }
        }
        Start-Sleep -Milliseconds 150
    } while ($watch.ElapsedMilliseconds -lt 18000)
    throw 'Updated workspace failed to become ready. Restoring the previous version.'
}
function Switch-InstalledVersion($State, $Package) {
    $listed = [bool]$State.PSObject.Properties['Listing']
    if ($listed) { Confirm-AppEntry $State }
    $old = $State.Current
    $oldPrevious = $State.Previous
    $stable = if ($State.PSObject.Properties['StableBuild']) { $State.StableBuild } else { '' }
    $checking = $false
    $oldVersions = $State.Versions
    $newEntry = $null
    $reuse = $false
    if ($Package) {
        # A crash between removing the empty folder and committing the
        # receipt must not let an upgrade reuse a still-retiring identity.
        if ($Package.Manifest.Id -ceq (Get-RetiringId $State)) {
            throw 'Complete the pending cleanup before reinstalling this build.'
        }
        $target = $Package.Manifest.Id
        $registered = @($oldVersions | Where-Object { $_.Id -ceq $target })
        if ($registered.Count) {
            # The approved release may already be retained behind a pinned
            # rollback build. Reuse only an intact exact match. Never add a
            # second receipt or remove this version on a failed restart.
            if ($target -ceq $old -or $registered.Count -ne 1 -or
                $registered[0].Hash -ine $Package.Manifest.Hash) {
                throw 'The package does not match this installed build.'
            }
            Confirm-Version $registered[0]
            $reuse = $true
        } elseif (Test-Path -LiteralPath (Join-Path $versions $target)) {
            throw 'Unregistered version directory.'
        }
    } else {
        $target = $State.Previous
        if (!$target -or $target -ceq $old) {throw 'No previous version to restore.'}
    }
    $wasRunning = (Get-InstalledService).State -eq 'Running'
    $priorHost = Get-ItemPropertyValue -LiteralPath $parameters -Name HostState -ErrorAction SilentlyContinue
    # A timed-out old workspace must leave no unregistered version folder.
    # Stage only once the previous host has released its files.
    Stop-Managed
    try {
        if ($Package -and !$reuse) { $newEntry = Install-Version $Package }
        Set-Image $target
        $State.Current = $target
        # A deliberately pinned, accepted release stays protected across
        # incremental upgrades. Unpinned installations keep the prior build.
        $State.Previous = if ($stable -and $stable -cne $target) { $stable } else { $old }
        if ($newEntry) { $State.Versions = @($oldVersions) + @($newEntry) }
        Write-Receipt $State
        if ($listed) { Update-AppEntry $State }
        Sync-DesktopEntries $State $old
        if ($wasRunning -and !$NoStart) {
            $checking = $true
            Start-Managed
            Wait-UpdatedWorkspace $target ($priorHost -in @('Ready','Suspended'))
        }
    } catch {
        $failure = $_
        Stop-Managed
        # A rejected package or failed preparation must not move the user
        # off their current version. Only a failed live upgrade falls back
        # to the specifically selected known-good release.
        $recover = if ($checking -and $Package -and $stable -and $stable -cne $target) { $stable } else { $old }
        Set-Image $recover
        $State.Current = $recover
        $State.Previous = if ($recover -ceq $old) { $oldPrevious } else { $old }
        $State.Versions = $oldVersions
        Write-Receipt $State
        if ($listed) { Update-AppEntry $State }
        Sync-DesktopEntries $State $target
        if ($newEntry) { [IO.Directory]::Delete((Join-Path $versions $newEntry.Id), $true) }
        if ($wasRunning) {
            Start-Managed
            Wait-UpdatedWorkspace $recover ($priorHost -in @('Ready','Suspended'))
        }
        throw $failure
    }
}
function Show-Installation {
    $svc = Get-InstalledService
    $folderExists = Test-Path -LiteralPath $base
    $registered = Test-Path -LiteralPath $reg
    $listed = Test-Path -LiteralPath $listingPath
    if (!$svc) {
        return [pscustomobject]@{Name=$name; Service='Absent'; Folder=$folderExists; Registration=$registered; AppEntry=$listed}
    }
    $state = Read-Receipt
    $info = Get-ItemProperty -LiteralPath $parameters
    [pscustomobject]@{
        Name=$name; Service=$svc.State; Startup=$svc.StartMode; Current=$state.Current
        Previous=$state.Previous; Directory=$base; OwnerMatches=($state.Owner -ceq $owner); AppEntry=$listed
        StableBuild=$(if ($state.PSObject.Properties['StableBuild']) { $state.StableBuild })
        HostState=($info | Select-Object -ExpandProperty HostState -ErrorAction Ignore)
        HostPid=($info | Select-Object -ExpandProperty HostPid -ErrorAction Ignore)
    }
}
if ($Action -eq 'Verify') {
    # No registration, named mutex, receipt, ACL or executable calls.
    $m = (Open-Package).Manifest
    [pscustomobject]@{BuildId=$m.Id; Count=$m.Files.Count; ManifestHash=$m.Hash; Verified=$true}
    return
}
if ($Action -eq 'Status') { Show-Installation; return }
# Serialize cooperating installers. Never take over an existing file tree.
$mutex = [Threading.Mutex]::new($false, "Global\$name.Installer")
$entered = $false
try {
    try { $entered = $mutex.WaitOne(0) } catch [Threading.AbandonedMutexException] { $entered = $true }
    if (!$entered) {throw 'Another Zephpane installer is active.'}
    if ($Action -eq 'Install') {
        Add-Installation (Open-Package)
    } elseif ($Action -eq 'Uninstall' -and !(Test-Path -LiteralPath $base) -and
              !(Test-Path -LiteralPath $reg) -and !(Get-InstalledService)) {
        # Repeated uninstall is a no-op.
    } else {
        $state = Read-Receipt
        if ($Action -eq 'Cleanup') { Invoke-VersionCleanup $state; return }
        if ($Action -ne 'Stop') { Confirm-Installation $state }
        switch ($Action) {
            'Start'     { Start-Managed -Reopen }
            'Stop'      { Stop-Managed }
            'Upgrade'   {
                $package = Open-Package
                $targetId = $package.Manifest.Id
                $installed = @($state.Versions | Where-Object { $_.Id -ceq $targetId })
                if ($targetId -ceq $state.Current) {
                    if ($installed.Count -ne 1 -or $installed[0].Hash -ine $package.Manifest.Hash) {
                        throw 'The package does not match this installed build.'
                    }
                    Invoke-WithSetupTools $state $VerifiedTools {
                        Sync-DesktopEntries $state $state.Current
                        if ($Wizard -and !$TestInstance) {
                            Stop-Managed
                            if (!$NoStart) { Start-Managed }
                        }
                    }
                } elseif ($installed.Count) {
                    # Retain the current manager on a return to an older
                    # payload, just like a local rollback.
                    Switch-InstalledVersion $state $package
                } else {
                    Invoke-WithSetupTools $state $VerifiedTools {
                        Switch-InstalledVersion $state $package
                    }
                }
            }
            'Rollback'  { Switch-InstalledVersion $state $null }
            'SelectRollback' { Select-RollbackBuild $state $RollbackBuild }
            'Uninstall' {
                Remove-Registration $state
                [IO.Directory]::Delete($base, $true)
            }
        }
    }
    Show-Installation
} finally {
    if ($entered) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}
