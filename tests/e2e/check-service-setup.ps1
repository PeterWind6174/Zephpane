# Synthetic package. No executable is invoked and -Install is never used.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$src = [IO.Path]::GetFullPath("$PSScriptRoot\..\..\scripts")
$root = Join-Path ([IO.Path]::GetTempPath()) ("Zephpane Setup " + [guid]::NewGuid().ToString('N'))
function Digest([string] $Path) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($Path))).Replace('-','').ToLowerInvariant() }
    finally { $sha.Dispose() }
}
function Reject([scriptblock] $Action, [string] $Pattern) {
    try { & $Action | Out-Null }
    catch { if ($_.Exception.Message -notmatch $Pattern) { throw }; return }
    throw "Unexpected verification success: $Pattern"
}
[void](New-Item -ItemType Directory -Path $root)
try {
    $build = 'phase1-0123456789ab'
    $manifest = "$root\service.sha256"
    $entry = "$root\Setup-ZephpaneService.ps1"
    $names = 'ZephpaneHost.exe','ZephpaneService.exe','qt.conf','Qt6Core.dll',
             'platforms/qwindows.dll','Notices/LICENSE','Notices/THIRD_PARTY.md'
    $lines = @('org.zephpane.service/1',$build)
    foreach ($name in $names) {
        $file = "$root\payload\$name"
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file))
        [IO.File]::WriteAllText($file, "Data only. $name")
        $lines += "$(Digest $file)  $name"
    }
    [IO.File]::WriteAllLines($manifest, [string[]]$lines, [Text.Encoding]::ASCII)
    $hash = Digest $manifest
    $source = [IO.File]::ReadAllText("$src\Setup-ZephpaneService.ps1")
    $source = $source.Replace('@BUILD@',$build).Replace('@MANIFEST@',$hash)
    $tools = 'Manage-ZephpaneService.ps1','Uninstall-ZephpaneService.cmd'
    foreach ($name in $tools) {
        [IO.File]::Copy("$src\$name","$root\$name")
        $source = $source.Replace("@$name@",(Digest "$root\$name"))
    }
    [IO.File]::WriteAllText($entry, $source, [Text.UTF8Encoding]::new($true))
    $check = & $entry
    if (!$check.Verified -or $check.Count -ne $names.Count -or $check.ManifestHash -ine $hash -or
        $check.BuildId -cne $build) { throw 'Incomplete inventory.' }
    Reject { & "$src\Setup-ZephpaneService.ps1" } 'source template'
    Reject { & $entry -ExpectedOwner 'other' } 'account changed'
    foreach ($name in @($tools) + @('service.sha256')) {
        $file = "$root\$name"
        $saved = [IO.File]::ReadAllBytes($file)
        [IO.File]::AppendAllText($file, '# unexpected')
        Reject { & $entry } 'Wrong or damaged setup file'
        [IO.File]::WriteAllBytes($file,$saved)
    }
    $file = "$root\payload\qt.conf"
    $saved = [IO.File]::ReadAllBytes($file)
    [IO.File]::AppendAllText($file,'unexpected')
    Reject { & $entry } 'Unowned or modified file'
    [IO.File]::Delete($file)
    Reject { & $entry } 'Missing program files'
    [IO.File]::WriteAllBytes($file,$saved)
    $other = "$root\payload\unlisted.txt"
    [IO.File]::WriteAllText($other,'unexpected')
    Reject { & $entry } 'Unowned or modified file'
    [IO.File]::Delete($other)
    if (!(& $entry).Verified) { throw 'Failed cleanup or retry.' }
    # Exercise helper rotation and failure recovery without a machine install.
    $errors = $null
    $tokens = $null
    $tree = [Management.Automation.Language.Parser]::ParseFile("$src\Manage-ZephpaneService.ps1", [ref]$tokens, [ref]$errors)
    if ($errors.Count) { throw 'Invalid installer syntax.' }
    foreach ($fn in $tree.EndBlock.Statements) {
        if ($fn -is [Management.Automation.Language.FunctionDefinitionAst] -and
            $fn.Name -in 'Assert-PlainPath','Get-ProgramHash','Write-Receipt','Write-ToolSet','Invoke-WithSetupTools') {
            . ([scriptblock]::Create($fn.Extent.Text))
        }
    }
    $helpers = $tools
    $base = "$root\fixture"
    $record = "$base\installation.json"
    $shaPattern = '^[a-fA-F0-9]{64}$'
    [void][IO.Directory]::CreateDirectory($base)
    $old = @{}
    $pins = @{}
    foreach ($tool in $helpers) {
        [IO.File]::WriteAllText("$base\$tool", 'old')
        $old[$tool] = Digest "$base\$tool"
        $pins[$tool] = Digest "$root\$tool"
    }
    $state = [pscustomobject]@{ Tools=[pscustomobject]$old }
    Write-Receipt $state
    Reject { Invoke-WithSetupTools $state $pins { throw 'simulated failure' } $root } 'simulated failure'
    foreach ($tool in $helpers) {
        if ((Digest "$base\$tool") -ne $old[$tool] -or
            (Get-Content $record -Raw | ConvertFrom-Json).Tools.$tool -ine $old[$tool]) { throw 'Stale tool rollback' }
    }
    Invoke-WithSetupTools $state $pins {} $root
    foreach ($tool in $helpers) {
        if ((Digest "$base\$tool") -ne $pins[$tool] -or
            (Get-Content $record -Raw | ConvertFrom-Json).Tools.$tool -ine $pins[$tool]) { throw 'Stale tool receipt' }
    }
    'service-setup: offline verify, wrong owner, helpers, manifest, payload, missing and extra files passed'
} finally {
    [IO.Directory]::Delete($root,$true)
}
