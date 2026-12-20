# Linux/macOS controllers are never service clients. This local Windows-only
# installer manages exactly one owned service and its versioned program files.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Install','Upgrade','Rollback','Start','Stop','Status','Uninstall')]
    [string] $Action,
    [string] $Bundle = $PSScriptRoot,
    [string] $ManifestHash,
    [switch] $TestInstance,
    [switch] $NoStart,
    [switch] $InteractiveUninstall
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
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
if ($Action -ne 'Status' -and (!$elevated -or $owner -notmatch '^S-1-5-21-[0-9-]+$')) {
    throw 'Run as the installing Windows user in an elevated terminal.'
}
$versions = Join-Path $base 'versions'
$record = Join-Path $base 'installation.json'
$reg = "HKLM:\SYSTEM\CurrentControlSet\Services\$name"
$parameters = "$reg\Parameters"
$helpers = @('Manage-ZephpaneService.ps1', 'Uninstall-ZephpaneService.cmd')
$format = 'org.zephpane.installed/1'
$buildPattern = '^phase1-[0-9a-f]{12}$'
$shaPattern = '^[a-fA-F0-9]{64}$'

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
function Confirm-Tree([string] $Directory, [hashtable] $Files) {
    # No recursion through reparse points. Unknown files also block removal.
    Assert-PlainPath $Directory $true
    $todo = [Collections.Generic.Stack[string]]::new()
    $todo.Push($Directory)
    $found = 0
    while ($todo.Count) {
        foreach ($file in Get-ChildItem -LiteralPath ($todo.Pop()) -Force) {
            $relative = $file.FullName.Substring($Directory.Length+1).Replace('\','/')
            if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Reparse point: $relative" }
            if ($file.PSIsContainer) {
                if (!($Files.Keys -like "$relative/*")) {throw "Unknown folder: $relative"}
                $todo.Push($file.FullName)
            } else {
                if (!$Files.ContainsKey($relative) -or
                    (Get-ProgramHash $file.FullName) -ne $Files[$relative]) {
                    throw "Unowned or modified file: $relative"
                }
                $found++
            }
        }
    }
    if ($found -ne $Files.Count) {throw 'Missing program files.'}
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
    [IO.File]::WriteAllText($temp, ($State | ConvertTo-Json -Depth 6), [Text.Encoding]::UTF8)
    if ([IO.File]::Exists($record)) {
        [IO.File]::Replace($temp, $record, "$temp.bak")
        [IO.File]::Delete("$temp.bak")
    }
    else { [IO.File]::Move($temp, $record) }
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
function Confirm-Installation($State) {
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
        if ($id -cnotmatch $buildPattern) {throw 'Invalid installed version.'}
        $known.Add($id, $true)
        $folder = Join-Path $versions $id
        Assert-PlainPath $folder $true
        $m = Read-Manifest "$folder\service.sha256" $version.Hash
        if ($m.Id -cne $id) {throw 'Receipt and installation disagree.'}
        $m.Files.Add('service.sha256', $version.Hash)
        Confirm-Tree $folder $m.Files
    }
    foreach ($entry in Get-ChildItem -LiteralPath $versions -Force) {
        if (!$known.ContainsKey($entry.Name)) {throw "Unowned version: $($entry.Name)"}
    }
    if (!$known.ContainsKey($State.Current) -or
        ($State.Previous -and !$known.ContainsKey($State.Previous))) {throw 'Unknown active or previous build.'}
}
function Start-Managed {
    $svc = Get-Service -Name $name
    if ($svc.Status -ne 'Running') { Start-Service -Name $name }
    $svc.WaitForStatus('Running', [TimeSpan]::FromSeconds(18))
    $svc.Dispose()
}
function Stop-Managed {
    $svc = Get-Service -Name $name
    if ($svc.Status -ne 'Stopped') { Stop-Service -Name $name }
    $svc.WaitForStatus('Stopped', [TimeSpan]::FromSeconds(20))
    $svc.Dispose()
    # Refuse to remove or swap a live tree. Never kill a portable host.
    foreach ($p in Get-CimInstance Win32_Process -Filter "Name='ZephpaneHost.exe' OR Name='ZephpaneService.exe'") {
        if ($p.ExecutablePath -and $p.ExecutablePath.StartsWith("$base\", [StringComparison]::OrdinalIgnoreCase)) {
            throw "An installed process is still draining. Retry after exit."
        }
    }
}
function Remove-Registration {
    Stop-Managed
    $svc = Get-InstalledService
    if (!$svc -or (Invoke-CimMethod -InputObject $svc -MethodName Delete).ReturnValue -ne 0) {
        throw 'SCM could not remove the service.'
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
function Add-Installation($Package) {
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
            Previous=''; Versions=@($entry); Tools=[pscustomobject]$tools}
        Write-Receipt $state
        Confirm-Installation $state
        $startMode = if ($TestInstance) {'Manual'} else {'Automatic'}
        $display = if ($TestInstance) {'Zephpane (validation)'} else {'Zephpane'}
        $svc = New-Service -Name $name -DisplayName $display -StartupType $startMode -BinaryPathName (Get-Image $entry.Id) -Description 'Starts the ordinary Zephpane workspace for its signed-in Windows owner.'
        $created = $true
        $svc.Dispose()
        [void](New-Item -Path $parameters)
        [void](New-ItemProperty -Path $parameters -Name 'OwnerSid' -Value $owner -PropertyType String)
        [void](Read-Receipt)
        if (!$NoStart) { Start-Managed }
    } catch {
        if ($created) { Remove-Registration }
        if (!(Get-InstalledService) -and !(Test-Path -LiteralPath $reg)) {
            [IO.Directory]::Delete($base, $true)
        }
        throw
    }
}

function Switch-InstalledVersion($State, $Package) {
    $old = $State.Current
    $oldPrevious = $State.Previous
    $oldVersions = $State.Versions
    $newEntry = $null
    if ($Package) {
        $newEntry = Install-Version $Package
        $target = $newEntry.Id
    } else {
        $target = $State.Previous
        if (!$target -or $target -ceq $old) {throw 'No previous version to restore.'}
    }
    $wasRunning = (Get-InstalledService).State -eq 'Running'
    try {
        Stop-Managed
        Set-Image $target
        $State.Current = $target
        $State.Previous = $old
        if ($newEntry) { $State.Versions = @($oldVersions) + @($newEntry) }
        Write-Receipt $State
        if ($wasRunning -and !$NoStart) { Start-Managed }
    } catch {
        $failure = $_
        Stop-Managed
        Set-Image $old
        $State.Current = $old
        $State.Previous = $oldPrevious
        $State.Versions = $oldVersions
        Write-Receipt $State
        if ($newEntry) { [IO.Directory]::Delete((Join-Path $versions $newEntry.Id), $true) }
        if ($wasRunning) { Start-Managed }
        throw $failure
    }
}
function Show-Installation {
    $svc = Get-InstalledService
    $folderExists = Test-Path -LiteralPath $base
    $registered = Test-Path -LiteralPath $reg
    if (!$svc) {
        return [pscustomobject]@{Name=$name; Service='Absent'; Folder=$folderExists; Registration=$registered}
    }
    $state = Read-Receipt
    $info = Get-ItemProperty -LiteralPath $parameters
    [pscustomobject]@{
        Name=$name; Service=$svc.State; Startup=$svc.StartMode; Current=$state.Current
        Previous=$state.Previous; Directory=$base; OwnerMatches=($state.Owner -ceq $owner)
        HostState=($info | Select-Object -ExpandProperty HostState -ErrorAction Ignore)
        HostPid=($info | Select-Object -ExpandProperty HostPid -ErrorAction Ignore)
    }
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
        if ($Action -ne 'Stop') { Confirm-Installation $state }
        switch ($Action) {
            'Start'     { Start-Managed }
            'Stop'      { Stop-Managed }
            'Upgrade'   { Switch-InstalledVersion $state (Open-Package) }
            'Rollback'  { Switch-InstalledVersion $state $null }
            'Uninstall' {
                Remove-Registration
                [IO.Directory]::Delete($base, $true)
            }
        }
    }
    Show-Installation
} finally {
    if ($entered) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}
