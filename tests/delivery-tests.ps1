# SPDX-License-Identifier: GPL-3.0-only
param([string]$PackageDirectory, [hashtable]$SourceHashes, [string]$EvidenceDirectory, [switch]$LegacyAttachments)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$projectRoot = Split-Path $PSScriptRoot
& (Join-Path $PSScriptRoot 'verified-catalog-tests.ps1')
function Require([bool]$Value, [string]$Message) { if (!$Value) { throw $Message } }
function Hash([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }

$names = @(& (Join-Path $projectRoot 'tools/release-sources.ps1') -ProjectRoot $projectRoot)

# Separate notice/update builds have their own switches. All other units belong to one group.
$units = foreach ($group in 'shared','launcher','setup','bridge') {
    $list = "tools/native/$group.rsp"
    Require ($names -ccontains $list) "Missing build list: $list"
    foreach ($line in [IO.File]::ReadAllLines((Join-Path $projectRoot $list))) {
        Require ($line -cmatch '^src\\[A-Za-z0-9_]+\.cpp$') "Invalid source path in $list"
        $line.Replace('\','/')
    }
}
$expectedUnits = @($names -cmatch '^src/.*\.cpp$' -cnotmatch '/(LauncherNotice|NoticeWindow|LauncherUpdate)\.cpp$')
Require (!(Compare-Object $expectedUnits $units -CaseSensitive)) 'Native source missing or duplicated across build lists'

$metadata=Get-Content -LiteralPath (Join-Path $projectRoot 'work/ui-build.json') -Raw | ConvertFrom-Json
Require ($metadata.kind -eq 'build' -and !$metadata.testHarness -and !$metadata.prototype) 'Production output came from a test build'
$assets=Join-Path $projectRoot $metadata.assetsDirectory
Require ([IO.File]::Exists((Join-Path $assets 'index.html')) -and ![IO.File]::Exists((Join-Path $assets 'prototype.html'))) 'Production assets must contain only the operational entry'
$setup=Join-Path $projectRoot 'outputs/ChatGPTLauncherSetup.exe'
$launcher=Join-Path $projectRoot 'outputs/ChatGPTProxyLauncher.exe'
$notice=Join-Path $projectRoot 'outputs/ChatGPTLauncherNotice.exe'
Require ((Hash $notice) -eq $metadata.noticeSha256) 'Notice executable differs from the same build'
Require ((Hash $setup) -eq $metadata.setupSha256 -and (Hash $launcher) -eq $metadata.launcherSha256) 'Outputs no longer match the same build'
function Test-LauncherReference([string]$Reference, [string]$Directory, [int]$Status, [string[]]$Expected) {
    $check = Join-Path $projectRoot 'tools/verify-launcher.ps1'
    $lines = @(powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $check -Setup $Reference -Directory $Directory)
    Require ($LASTEXITCODE -eq $Status) "Unexpected verifier status $LASTEXITCODE"
    foreach ($prefix in $Expected) {
        Require (@($lines | Where-Object { $_.StartsWith($prefix) }).Count -eq 1) "Missing verification result $prefix"
    }
}
Test-LauncherReference $setup (Split-Path $notice) 0 @('OK  ChatGPTProxyLauncher.exe','OK  ChatGPTLauncherNotice.exe')
$scratch = Join-Path $projectRoot ('work\verify pair '+[guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($scratch)
$copy = Join-Path $scratch 'ChatGPTProxyLauncher.exe'
$bytes = [IO.File]::ReadAllBytes($launcher)
$bytes[$bytes.Length-1] = $bytes[$bytes.Length-1] -bxor 1
[IO.File]::WriteAllBytes($copy,$bytes)
Test-LauncherReference $setup $scratch 1 @('MISMATCH  ChatGPTProxyLauncher.exe','MISSING  ChatGPTLauncherNotice.exe')
$copyNotice = Join-Path $scratch 'ChatGPTLauncherNotice.exe'
[IO.File]::WriteAllBytes($copyNotice,[byte[]]@(0))
$held = [IO.File]::Open($copy,'Open','Read','None')
try { Test-LauncherReference $setup $scratch 1 @('UNREADABLE  ChatGPTProxyLauncher.exe','MISMATCH  ChatGPTLauncherNotice.exe') }
finally { $held.Dispose() }
Test-LauncherReference $notice $scratch 2 @('REFERENCE')
Write-Host 'PASS offline file verification: matching, tampered, missing, locked, truncated and invalid reference'
$setupVersion=[Diagnostics.FileVersionInfo]::GetVersionInfo($setup).FileVersion
Require ($setupVersion -eq [Diagnostics.FileVersionInfo]::GetVersionInfo($launcher).FileVersion) 'EXE versions differ'
$packageVersion=(Get-Content -LiteralPath (Join-Path $projectRoot 'frontend/package.json') -Raw | ConvertFrom-Json).version
Require ($setupVersion -ceq $packageVersion) 'Release label differs from package version'
foreach ($pair in @(@($setup,'Setup'),@($launcher,'Launcher'),@($notice,'Notice'))) {
    $info=[Diagnostics.FileVersionInfo]::GetVersionInfo($pair[0])
    $fixed='{0}.{1}.{2}.{3}' -f $info.FileMajorPart,$info.FileMinorPart,$info.FileBuildPart,$info.FilePrivatePart
    $manifest=[xml][IO.File]::ReadAllText((Join-Path $projectRoot ('src/'+$pair[1]+'.manifest')))
    Require ($fixed -ceq $manifest.assembly.assemblyIdentity.version -and $info.ProductVersion -ceq $packageVersion) 'Fixed or product version mismatch'
}
function Assert-NoBuildPath([byte[]]$Bytes) {
    # Rust locations are UTF-8. Win32 resources may contain UTF-16 at either byte offset.
    foreach ($mode in @('utf8','even','odd')) {
        $text = if ($mode -eq 'utf8') { [Text.Encoding]::UTF8.GetString($Bytes) }
        else {
            $start = [int]($mode -eq 'odd')
            [Text.Encoding]::Unicode.GetString($Bytes,$start,$Bytes.Length-$start)
        }
        $text = $text.Replace('/','\')
        foreach ($root in @($projectRoot, $env:USERPROFILE)) {
            if (!$root) { continue }
            $prefix = $root.Replace('/','\').TrimEnd('\') + '\'
            Require ($text.IndexOf($prefix,[StringComparison]::OrdinalIgnoreCase) -lt 0) 'Production EXE contains a local build path'
        }
    }
}
$binaryText=[Text.Encoding]::UTF8.GetString([IO.File]::ReadAllBytes($setup))
foreach($marker in @('CHATGPT_SETUP_TEST_ROOT','CHATGPT_SETUP_TEST_SAVE_DELAY_MS','test harness requires an explicit root')) {
    Require (!$binaryText.Contains($marker)) "Production EXE contains test code: $marker"
}

function Read-Imports([string]$Path) {
    $bytes=[IO.File]::ReadAllBytes($Path)
    Assert-NoBuildPath $bytes
    $pe=[BitConverter]::ToInt32($bytes,0x3c)
    Require ([BitConverter]::ToUInt32($bytes,$pe) -eq 0x4550 -and [BitConverter]::ToUInt16($bytes,$pe+4) -eq 0x8664) 'Expected a Windows x64 PE'
    $optional=$pe+24
    Require ([BitConverter]::ToUInt16($bytes,$optional) -eq 0x20b) 'Expected PE32+'
    $sections=$optional+[BitConverter]::ToUInt16($bytes,$pe+20)
    $sectionCount=[BitConverter]::ToUInt16($bytes,$pe+6)
    function Offset([uint32]$Rva) {
        for($index=0;$index -lt $sectionCount;$index++) {
            $section=$sections+40*$index
            $start=[BitConverter]::ToUInt32($bytes,$section+12)
            $size=[Math]::Max([BitConverter]::ToUInt32($bytes,$section+8),[BitConverter]::ToUInt32($bytes,$section+16))
            if($Rva -ge $start -and $Rva -lt $start+$size) { return [int]([BitConverter]::ToUInt32($bytes,$section+20)+$Rva-$start) }
        }
        throw 'Invalid import-table address'
    }
    $importRva=[BitConverter]::ToUInt32($bytes,$optional+120)
    if(!$importRva) { return }
    $entry=Offset $importRva
    while($nameRva=[BitConverter]::ToUInt32($bytes,$entry+12)) {
        $start=Offset $nameRva; $end=$start
        while($bytes[$end]) { $end++ }
        [Text.Encoding]::ASCII.GetString($bytes,$start,$end-$start)
        $entry+=20
    }
}
$update=Join-Path $projectRoot 'work/update/ChatGPTLauncherUpdate.exe'
$policy=Join-Path $projectRoot 'tools/release-level.json'
& (Join-Path $projectRoot 'work/update-tests.exe') --resources $setup $launcher $update (Hash $policy) (Hash $update)
Require ($LASTEXITCODE -eq 0) 'Wrong update helper, digest or release policy resource'
$toastText=[Text.Encoding]::Unicode.GetString([IO.File]::ReadAllBytes($update))
foreach ($tag in 'zh-CN','en-US','ja-JP') {
    $messages=(Get-Content -LiteralPath (Join-Path $projectRoot "locales/$tag.json") -Raw -Encoding UTF8 | ConvertFrom-Json).strings
    foreach ($key in 'ui.update.available','ui.update.important') {
        Require ($toastText.Contains($messages.$key)) "Missing updater text $tag $key"
    }
    Require (!$toastText.Contains($messages.'setup.option.startup')) "Updater includes unrelated setup catalog $tag"
}
Write-Host 'PASS update notification resources: ordinary and important text in three languages'
foreach($exe in @($setup,$launcher,$notice,$update)) {
    $imports=@(Read-Imports $exe)
    # UCRT/API-set imports are Windows 10+ system components. Reject redistributable
    # VC++ libraries and a separate WebView loader, not the OS-provided UCRT.
    Require (@($imports | Where-Object { $_ -match '^(vcruntime|msvcp|msvcr\d|ucrtbased|WebView2Loader)' }).Count -eq 0) 'EXE requires a separate C++ runtime or WebView loader DLL'
    if($exe -eq $launcher) { Require (@($imports | Where-Object { $_ -match 'webview|tauri|winhttp' }).Count -eq 0) 'Standalone launcher gained a frontend or networking dependency' }
}

$capability=Get-Content -LiteralPath (Join-Path $projectRoot 'frontend/src-tauri/capabilities/main-window.json') -Raw | ConvertFrom-Json
$config=Get-Content -LiteralPath (Join-Path $projectRoot 'frontend/src-tauri/tauri.conf.json') -Raw | ConvertFrom-Json
$enabled=@($config.app.security.capabilities)
Require ($capability.permissions -ccontains 'allow-setup-feedback') 'Missing main window feedback permission'
Require ($binaryText.Contains('setup_feedback')) 'Tauri stripped the feedback command'
Require ($capability.permissions -ccontains 'allow-verify-program-source') 'Missing main window verification permission'
Require ($binaryText.Contains('verify_program_source')) 'Tauri stripped the source verification command'
Require ($capability.permissions -ccontains 'allow-verification-settings') 'Missing main window verification settings permission'
Require ($binaryText.Contains('verification_settings')) 'Tauri stripped verification settings'
Require ($enabled.Count -eq 1 -and $enabled[0] -ceq $capability.identifier) 'Desktop configuration must select the main window capability'
Require (($capability.windows -join ',') -ceq 'main' -and !($capability.PSObject.Properties.Name -contains 'remote')) 'Desktop commands must be limited to the local main window'
Write-Host "PASS delivery: $($names.Count) source files, production features/assets, same-build EXEs, no redistributable DLLs and local permissions"

if($PackageDirectory) {
    if (!$EvidenceDirectory) {
        if (Test-Path -LiteralPath (Join-Path $PackageDirectory 'launcher.update.json')) {
            $EvidenceDirectory = $PackageDirectory
            $LegacyAttachments = $true
        } elseif (Test-Path -LiteralPath ($PackageDirectory + '-evidence')) {
            $EvidenceDirectory = $PackageDirectory + '-evidence'
        } else { $EvidenceDirectory = Join-Path $projectRoot "Releases\.evidence\v$setupVersion" }
    }
    $expectBoth = $setupVersion -ceq '1.5.1' -and !!$env:CHATGPT_CHATROUTE_PACKAGE
    Require ($LegacyAttachments.IsPresent -eq $expectBoth) 'Only v1.5.1 ships the two compatibility files'
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip=[IO.Compression.ZipFile]::OpenRead((Join-Path $PackageDirectory 'ChatGPTLauncher-source.zip'))
    try {
        Require ($zip.Entries.Count -eq $names.Count) 'Source ZIP entry count differs'
        $remaining = [Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
        foreach ($name in $names) {
            $expected = if ($SourceHashes) { $SourceHashes[$name] } else { Hash (Join-Path $projectRoot $name) }
            $remaining.Add('ChatGPTLauncher-source/' + $name, $expected)
        }
        foreach($entry in $zip.Entries) {
            $key = $entry.FullName
            Require ($remaining.ContainsKey($key)) "Unexpected or duplicate source ZIP entry: $key"
            $stream = $entry.Open()
            try { $hash = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
            finally { $stream.Dispose() }
            Require ($hash -eq $remaining[$key]) "Source ZIP content differs: $key"
            $null = $remaining.Remove($key)
        }
        Require ($remaining.Count -eq 0) 'Missing source ZIP entry'
    } finally { $zip.Dispose() }
    $checksums=@(Get-Content -LiteralPath (Join-Path $PackageDirectory 'SHA256SUMS.txt'))
    $files = @('ChatGPTLauncherSetup.exe','ChatGPTProxyLauncher.exe','ChatGPTLauncher-source.zip')
    if ($env:CHATGPT_CHATROUTE_PACKAGE) {
        if ($LegacyAttachments) { $files += 'chatroute.build.json' }
        $build = Get-Content -LiteralPath (Join-Path $EvidenceDirectory 'chatroute.build.json') -Raw | ConvertFrom-Json
        Require ($build.entrySha256 -ceq (Hash (Join-Path $env:CHATGPT_CHATROUTE_PACKAGE 'ChatRoute.exe'))) 'Wrong worker'
        Require ($build.files.'sdk/WinDivert.dll' -ceq (Hash (Join-Path $env:CHATGPT_CHATROUTE_PACKAGE 'sdk/WinDivert.dll'))) 'Wrong DLL'
        Require ($build.displaySha256 -ceq (Hash (Join-Path $projectRoot 'extensions/chatroute/companion.ui.json'))) 'Wrong display'
        Require ($build.tag -ceq "v$setupVersion" -and $build.sourceCommit -cmatch '^[a-f0-9]{40}$') 'Wrong release'
    }
    if ($LegacyAttachments) {
        $files += 'launcher.update.json'
        foreach ($file in $files | Where-Object { $_.EndsWith('.json') }) {
            Require ((Hash (Join-Path $PackageDirectory $file)) -ceq (Hash (Join-Path $EvidenceDirectory $file))) 'Legacy evidence mismatch'
        }
    }
    $actualFiles = @(Get-ChildItem -LiteralPath $PackageDirectory -Force | ForEach-Object Name)
    Require (!(Compare-Object ($files + 'SHA256SUMS.txt') $actualFiles -CaseSensitive)) 'Unexpected release attachment'
    $update = Get-Content -LiteralPath (Join-Path $EvidenceDirectory 'launcher.update.json') -Raw | ConvertFrom-Json
    Require ($update.tag -ceq ('v' + [Diagnostics.FileVersionInfo]::GetVersionInfo($setup).FileVersion)) 'Incorrect update version'
    $pinned = Get-Content -LiteralPath (Join-Path $projectRoot 'tools/release-level.json') -Raw | ConvertFrom-Json
    Require ($update.level -ceq $pinned.level -and $update.latestImportant -ceq $pinned.latestImportant -and $update.tag -ceq $pinned.tag) 'Update policy mismatch'
    if ($setupVersion -ceq '1.5.1' -and $update.sourceCommit -ne ('0' * 40)) {
        Require ($expectBoth -and $update.level -ceq 'important' -and $update.latestImportant -ceq 'v1.5.1') 'Invalid transition release'
    }
    Require ($update.schemaVersion -eq 1 -and $update.sourceCommit -cmatch '^[0-9a-f]{40}$') 'Invalid update manifest'
    if ($env:CHATGPT_CHATROUTE_PACKAGE) { Require ($update.sourceCommit -ceq $build.sourceCommit) 'Different source commits' }
    Require ($checksums.Count -eq $files.Count) 'Unexpected checksum count'
    foreach($name in $files) {
        Require ($checksums -ccontains ((Hash (Join-Path $PackageDirectory $name))+'  '+$name)) "Package checksum mismatch: $name"
    }
    foreach($name in @('ChatGPTLauncherSetup.exe','ChatGPTProxyLauncher.exe')) {
        Require ((Hash (Join-Path $PackageDirectory $name)) -eq (Hash (Join-Path $projectRoot ('outputs/'+$name)))) "Packaged binary differs: $name"
    }
    Write-Host 'PASS local package: both EXEs, exact source allowlist and SHA-256 checksums'
}
