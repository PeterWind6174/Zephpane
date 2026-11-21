param([string]$TestRoot="$env:USERPROFILE\ZephpanePhase1")
$ErrorActionPreference = 'Stop'
$dir = "$TestRoot\tools\offline"
New-Item -Force -ItemType Directory $dir | Out-Null
function Get-PinnedFile($url,$path,$sha) {
    if (!(Test-Path $path) -or (Get-FileHash $path).Hash -ne $sha) {
        & curl.exe -fLsS --retry 2 $url -o "$path.part"
        if ($LASTEXITCODE -or (Get-FileHash "$path.part").Hash -ne $sha) { throw "Failed checksum for $url" }
        Move-Item -Force "$path.part" $path
    }
}
Push-Location $dir
try {
    Get-PinnedFile 'https://github.com/livekit/rust-sdks/releases/download/webrtc-51ef663/webrtc-win-x64-release.zip' 'webrtc.zip' '0a56a5c91b3b7b4222082b8a09388d16a802cde22d67295beb24c55700755b30'
    tar.exe -xf webrtc.zip
    if ($LASTEXITCODE) { throw 'WebRTC extraction failed' }
    $hash = @{
        cargo='efb63c35df751dbd58b7aa73d6a43d75b00bd356bfdb925901e85379d0de108a'
        rustc='4f1f70145ab94e1036b6a9fb0a1fa1393352999701699aedab4dd2724047149e'
        'rust-std'='24ad2f28791e08a573b9c7df5efa3ace884eecd1fa7e7f5b62c65f4b49bb4532'
    }
    New-Item -Force -ItemType Directory rust | Out-Null
    foreach ($name in $hash.Keys) {
        $prefix="$name-1.100.0-x86_64-pc-windows-msvc"
        Get-PinnedFile "https://static.rust-lang.org/dist/2026-11-12/$prefix.tar.xz" "$name.tar.xz" $hash[$name]
        tar.exe -xf "$name.tar.xz"
        if ($LASTEXITCODE) { throw "Cannot extract $prefix" }
        foreach ($component in (Get-Content "$prefix/components")) {
            Copy-Item -Recurse -Force "$prefix/$component/*" rust
        }
    }
    & .\rust\bin\rustc.exe -Vv
} finally { Pop-Location }
