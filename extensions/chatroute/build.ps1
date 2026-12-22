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
    [switch]$TestPackets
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
    "constexpr auto SkySize = $((Get-Item -LiteralPath $SkydiveExe).Length)LL;"
    "constexpr auto MeetSize = $((Get-Item -LiteralPath $MeetingsExe).Length)LL;"
    "constexpr auto LibSize = $((Get-Item -LiteralPath (Join-Path $runtime 'WinDivert.dll')).Length)LL;"
    "constexpr char SkyHash[] = ""$sky"";"
    "constexpr char MeetHash[] = ""$meet"";"
    "constexpr char LibHash[] = ""$lib"";"
) | Set-Content -LiteralPath (Join-Path $build 'TargetPins.h') -Encoding ascii

Push-Location -LiteralPath $root
try {
    # Keep the relay speed-optimized. The controller and JSON/file helpers run only on setup and exit.
    $cl = "cl /nologo @tools\msvc-common.rsp /MT /D_WIN32_WINNT=0x0A00 /I$folder /Fo:$folder\"
    $common = "$folder\AutomationJson.obj $folder\AutomationIO.obj"
    $libs = 'ws2_32.lib iphlpapi.lib bcrypt.lib advapi32.lib shell32.lib ole32.lib'
    $compile = "call tools\msvc-env.cmd && $cl /O1 /guard:cf /c extensions\chatroute\Controller.cpp src\AutomationJson.cpp src\AutomationIO.cpp" +
        " && $cl /O2 /guard:cf /Fe:$folder\package\ChatRoute.exe extensions\chatroute\Worker.cpp $folder\Controller.obj $common" +
        " /link /OPT:REF /OPT:ICF /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup /guard:cf /DYNAMICBASE /NXCOMPAT $libs"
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
$manifest.config.socksPort = $SocksPort
$manifest.config.rtcSocksPort = $RtcSocksPort
$manifest.config.quicSocksPort = $QuicSocksPort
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
