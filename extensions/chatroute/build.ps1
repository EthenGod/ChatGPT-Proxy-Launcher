# SPDX-License-Identifier: GPL-3.0-only
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Sdk,
    [Parameter(Mandatory)][string]$SkydiveExe,
    [Parameter(Mandatory)][string]$MeetingsExe,
    [Parameter(Mandatory)][ValidateRange(1,65535)][int]$SocksPort,
    [ValidateRange(0,65535)][int]$RtcSocksPort = 0,
    [ValidateRange(0,65535)][int]$QuicSocksPort = 0,
    [switch]$RequestElevation,
    [switch]$WithSetup,
    [switch]$TestPackets,
    [Version]$SkydivePackageVersion
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
function Get-TargetDigest([string]$File,[string]$Name) {
    $item = Get-Item -LiteralPath $File
    if ($item.Name -ine $Name -or $item.Length -lt 1 -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a regular $Name"
    }
    (Get-FileHash -Algorithm SHA256 -LiteralPath $item.FullName).Hash
}
$sky = Get-TargetDigest $SkydiveExe 'Skydive.exe'
$meet = Get-TargetDigest $MeetingsExe 'ChatGPT Meetings.exe'
# Never infer a version from an unrelated installed package. A copied,
# unversioned baseline stays hash-only unless its builder supplies the version.
$source = (Get-Item -LiteralPath $SkydiveExe).FullName
if ($source -match '\\OpenAI\.Codex_(\d+\.\d+\.\d+\.\d+)_x64__2p2nqsd0c76g0\\app\\resources\\skydive\\Skydive\.exe$') {
    $fromPath = [Version]$Matches[1]
    if ($SkydivePackageVersion -and $SkydivePackageVersion -ne $fromPath) { throw 'Skydive package version mismatch.' }
    $SkydivePackageVersion = $fromPath
}
$floor = '0000000000000000'
if ($SkydivePackageVersion) {
    $parts = @($SkydivePackageVersion.Major,$SkydivePackageVersion.Minor,$SkydivePackageVersion.Build,$SkydivePackageVersion.Revision)
    if (($parts | Measure-Object -Minimum).Minimum -lt 0 -or ($parts | Measure-Object -Maximum).Maximum -gt 65535 -or
        $SkydivePackageVersion -eq [Version]'0.0.0.0') { throw 'Expected a nonzero four-part package version.' }
    $floor = ($parts | ForEach-Object { $_.ToString('X4') }) -join ''
} else {
    Write-Warning 'No package version. Skydive will require an exact hash. Use -SkydivePackageVersion for a copied baseline.'
}
$lib = 'C1E060EE19444A259B2162F8AF0F3FE8C4428A1C6F694DCE20DE194AC8D7D9A2'
$header = '5017A1768C1592FD664C0C2D3D2D30F81FAD4AB98D322B1914C6F0A33FCACDF9'
$folder = 'work\chatroute-' + [Guid]::NewGuid().ToString('N')
$build = Join-Path $root $folder
$package = Join-Path $build 'package'
$runtime = Join-Path $package 'sdk'
$null = [IO.Directory]::CreateDirectory($runtime)
Copy-Item -LiteralPath (Join-Path $Sdk 'WinDivert.dll') -Destination $runtime
Copy-Item -LiteralPath (Join-Path $Sdk 'LICENSE') -Destination $runtime
Copy-Item -LiteralPath (Join-Path $Sdk 'windivert.h') -Destination $build
if ((Get-TargetDigest (Join-Path $runtime 'WinDivert.dll') 'WinDivert.dll') -ne $lib -or
    (Get-TargetDigest (Join-Path $build 'windivert.h') 'windivert.h') -ne $header) {
    throw 'Expected WinDivert 2.2.2-A x64 DLL and header.'
}
@(
    "constexpr auto SkyVersion = 0x${floor}ULL;"
    "constexpr auto SkySize = $((Get-Item -LiteralPath $SkydiveExe).Length)LL;"
    "constexpr auto MeetSize = $((Get-Item -LiteralPath $MeetingsExe).Length)LL;"
    "constexpr auto LibSize = $((Get-Item -LiteralPath (Join-Path $runtime 'WinDivert.dll')).Length)LL;"
    "constexpr char SkyHash[] = ""$sky"";"
    "constexpr char MeetHash[] = ""$meet"";"
    "constexpr char LibHash[] = ""$lib"";"
) | Set-Content -LiteralPath (Join-Path $build 'TargetPins.h') -Encoding ascii

Push-Location -LiteralPath $root
try {
    # Link only the on-demand fallback. QUIC diagnostics stay in the configurator.
    $previous = @{}
    foreach ($key in 'PATH','CARGO_HOME','CARGO_TARGET_DIR','CARGO_ENCODED_RUSTFLAGS') {
        $previous[$key] = [Environment]::GetEnvironmentVariable($key)
    }
    try {
        if ($env:CHATGPT_RUST_BIN) { $env:PATH = "$env:CHATGPT_RUST_BIN;$env:PATH" }
        if (!$env:CARGO_HOME -and (Test-Path 'work\ui-toolchain\cargo')) {
            $env:CARGO_HOME = Join-Path $root 'work\ui-toolchain\cargo'
        }
        $env:CARGO_TARGET_DIR = Join-Path $root 'work\voice-target'
        $env:CARGO_ENCODED_RUSTFLAGS = '-Ctarget-feature=+crt-static'+[char]31+"--remap-path-prefix=$root=."
        if ($env:USERPROFILE) { $env:CARGO_ENCODED_RUSTFLAGS += [string][char]31+"--remap-path-prefix=$env:USERPROFILE=." }
        & cargo.exe rustc -p voice-route --lib --release --crate-type staticlib --locked --manifest-path frontend\Cargo.toml | Out-Host
        if ($LASTEXITCODE) { throw "ChatRoute UDP build failed ($LASTEXITCODE)" }
    } finally {
        foreach ($key in $previous.Keys) { [Environment]::SetEnvironmentVariable($key,$previous[$key]) }
    }
    # Keep the relay speed-optimized. The controller and JSON/file helpers run only on setup and exit.
    $cl = "cl /nologo @tools\msvc-common.rsp /MT /D_WIN32_WINNT=0x0A00 /I$folder /Fo:$folder\"
    $common = "$folder\AutomationJson.obj $folder\AutomationIO.obj $folder\TargetFiles.obj"
    # The common case uses only the embedded pins. Keep verification libraries
    # off the controller and relay startup paths until a newer version exists.
    $libs = 'ws2_32.lib iphlpapi.lib bcrypt.lib advapi32.lib shell32.lib ole32.lib shlwapi.lib wintrust.lib crypt32.lib onecoreuap.lib' +
        ' delayimp.lib /DELAYLOAD:wintrust.dll /DELAYLOAD:crypt32.dll /DELAYLOAD:shlwapi.dll'
    $compile = "call tools\msvc-env.cmd && $cl /O1 /DCHATROUTE_UDP_POLICY /guard:cf /c extensions\chatroute\Controller.cpp extensions\chatroute\TargetFiles.cpp src\AutomationJson.cpp src\AutomationIO.cpp" +
        " && $cl /O2 /guard:cf /Fe:$folder\package\ChatRoute.exe extensions\chatroute\Worker.cpp $folder\Controller.obj $common" +
        " /link /OPT:REF /OPT:ICF /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup /guard:cf /DYNAMICBASE /NXCOMPAT $libs work\voice-target\release\voice_route.lib userenv.lib ntdll.lib"
    & cmd.exe /d /c $compile | Out-Host
    if ($LASTEXITCODE) { throw "ChatRoute build failed ($LASTEXITCODE)" }
    if ($TestPackets -or $WithSetup) {
        $testSdk = Join-Path $build 'sdk'
        $null = [IO.Directory]::CreateDirectory($testSdk)
        Copy-Item -LiteralPath (Join-Path $runtime 'WinDivert.dll') -Destination $testSdk
        $testCompile = "call tools\msvc-env.cmd && $cl /O2 /Fe:$folder\packet-tests.exe tests\chatroute-packets.cpp $common /link $libs"
        & cmd.exe /d /c $testCompile | Out-Host
        if ($LASTEXITCODE) { throw "Packet test build failed ($LASTEXITCODE)" }
        & (Join-Path $build 'packet-tests.exe') | Out-Host
        if ($LASTEXITCODE) { throw "Packet tests failed ($LASTEXITCODE)" }
    }
} finally { Pop-Location }
$manifest = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'companion.json') -Encoding utf8 -Raw | ConvertFrom-Json
$manifest.settings[0].default = $SocksPort
$manifest.settings[1].default = $RtcSocksPort -ne 0
$manifest.settings[2].default = $QuicSocksPort -ne 0
if (($RtcSocksPort -and $RtcSocksPort -ne $SocksPort) -or ($QuicSocksPort -and $QuicSocksPort -ne $SocksPort)) {
    # Respect explicitly supplied, independent relay ports.
    $manifest.settings[3].default = ''
}
if ($RtcSocksPort -and $RtcSocksPort -ne $SocksPort) { $manifest.config | Add-Member -NotePropertyName rtcSocksPort -NotePropertyValue $RtcSocksPort }
if ($QuicSocksPort -and $QuicSocksPort -ne $SocksPort) { $manifest.config | Add-Member -NotePropertyName quicSocksPort -NotePropertyValue $QuicSocksPort }
$manifest.config.requestElevation = [bool]$RequestElevation
$path = Join-Path $package 'companion.json'
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'companion.ui.json') -Destination $package
[IO.File]::WriteAllText($path,($manifest | ConvertTo-Json -Depth 10),[Text.UTF8Encoding]::new($false))
$path
if ($WithSetup) {
    $before = $env:CHATGPT_CHATROUTE_PACKAGE
    try {
        $env:CHATGPT_CHATROUTE_PACKAGE = $package
        & (Join-Path $root 'build.cmd') | Out-Host
        if ($LASTEXITCODE) { throw "Configuration tool build failed ($LASTEXITCODE)" }
    } finally { $env:CHATGPT_CHATROUTE_PACKAGE = $before }
}
