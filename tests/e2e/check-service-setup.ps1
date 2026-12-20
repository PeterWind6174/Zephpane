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
    'service-setup: offline verify, wrong owner, helpers, manifest, payload, missing and extra files passed'
} finally {
    [IO.Directory]::Delete($root,$true)
}
