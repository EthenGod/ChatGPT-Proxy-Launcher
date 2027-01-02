# SPDX-License-Identifier: GPL-3.0-only
param(
    [ValidateSet('build', 'native', 'core', 'host-contract', 'launcher', 'dev', 'check', 'test', 'harness', 'prototype', 'sample')][string]$Command = 'build',
    [string]$RustBin = $env:CHATGPT_RUST_BIN,
    # Used by the full test pipeline after its native build has succeeded.
    [switch]$ReuseNativeBuild
)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path $PSScriptRoot
$previous = @{}
foreach ($name in @('PATH', 'CARGO_HOME', 'CARGO_TARGET_DIR', 'npm_config_cache', 'CHATGPT_UI_DIST', 'CHATGPT_UI_PROTOTYPE', 'CHATGPT_UI_TEST_LAUNCHER', 'CHATGPT_SETUP_TEST_ROOT', 'TAURI_CONFIG')) {
    $previous[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
}
function Check-Exit([string]$Step) { if ($LASTEXITCODE -ne 0) { throw "$Step failed: $LASTEXITCODE" } }
$buildLock = $null
try {
    $env:CARGO_TARGET_DIR = Join-Path $projectRoot 'work\ui-target'
    # Cargo releases its own lock before we copy and identify the executable.
    # A workspace lock also protects the native resources shared by all variants.
    $null = [IO.Directory]::CreateDirectory($env:CARGO_TARGET_DIR)
    $lockPath = Join-Path $env:CARGO_TARGET_DIR 'desktop-build.lock'
    while (!$buildLock) {
        try { $buildLock = [IO.File]::Open($lockPath, 'OpenOrCreate', 'ReadWrite', 'None') }
        catch [IO.IOException] {
            if (($_.Exception.GetBaseException().HResult -band 65535) -ne 32) { throw }
            Start-Sleep -Milliseconds 250
        }
    }
    if ($Command -in @('launcher', 'native')) {
        & (Join-Path $projectRoot 'tools\build-native.cmd') $Command
        Check-Exit 'Native build'
        return
    }
    if ($RustBin) { $env:PATH = [IO.Path]::GetFullPath($RustBin) + ';' + $env:PATH }
    $extraTools = Join-Path $projectRoot 'work\ui-toolchain\bin'
    if (Test-Path -LiteralPath $extraTools) { $env:PATH = $extraTools + ';' + $env:PATH }
    if (!(Get-Command cargo.exe -ErrorAction SilentlyContinue)) { throw 'Rust MSVC toolchain required. Pass -RustBin or set CHATGPT_RUST_BIN.' }
    $env:CARGO_HOME = Join-Path $projectRoot 'work\ui-toolchain\cargo'
    $env:npm_config_cache = Join-Path $projectRoot 'work\npm-cache'
    if ($Command -eq 'core') {
        # This path does not need npm, a page bundle, WebView2 or any deployed EXE.
        & (Join-Path $projectRoot 'tools\locales.ps1') -Generate
        Push-Location $PSScriptRoot
        try {
            $graph = & cargo.exe tree --locked -p launcher-setup-core --edges normal,build --prefix none --format '{p}'
            Check-Exit 'Setup core dependencies'
            if ($graph -match '^(tauri|wry|webview2|nsh)(-| )') { throw 'Setup core depends on a UI runtime' }
            & cargo.exe test --locked -p launcher-setup-core --release
            Check-Exit 'Setup core tests'
            & cargo.exe test --locked -p voice-route --release
            Check-Exit 'ChatRoute UDP fallback tests'
            & cargo.exe test --locked -p voice-route --release --features diagnostics
            Check-Exit 'ChatRoute UDP diagnostic tests'
        }
        finally { Pop-Location }
        return
    }
    $visualPreview = $Command -in @('prototype', 'sample')
    $env:CHATGPT_UI_PROTOTYPE = $(if ($visualPreview) { '1' } else { '0' })
    if ($Command -ne 'host-contract') {
        # A fresh asset directory avoids embedding stale bundles, without deleting files.
        $buildId = [guid]::NewGuid().ToString('N')
        $env:CHATGPT_UI_DIST = Join-Path $projectRoot ('work\ui-assets\' + $buildId)
        [IO.Directory]::CreateDirectory($env:CHATGPT_UI_DIST) | Out-Null
        # A drive-qualified path is parsed as a URL by Tauri's untagged config enum.
        $env:TAURI_CONFIG = @{build=@{frontendDist=('../../work/ui-assets/' + $buildId)}} | ConvertTo-Json -Compress
        $configFile = Join-Path $projectRoot ('work\ui-assets\' + $buildId + '.tauri.json')
        [IO.File]::WriteAllText($configFile, $env:TAURI_CONFIG)
        if (!(Test-Path -LiteralPath (Join-Path $PSScriptRoot 'node_modules\typescript'))) { throw 'Run npm ci in frontend first.' }
    }
    Push-Location $projectRoot
    try {
        $testLauncher = $Command -ne 'build' -and !$ReuseNativeBuild
        $env:CHATGPT_UI_TEST_LAUNCHER = if ($testLauncher) { '1' } else { '0' }
        $launcherPath = Join-Path $projectRoot $(if ($testLauncher) { 'work\ui-test-native\ChatGPTProxyLauncher.exe' } else { 'outputs\ChatGPTProxyLauncher.exe' })
        if ($testLauncher) { & $env:ComSpec /d /c tools\build-native.cmd test-launcher; Check-Exit 'Test launcher build' }
        elseif (!$ReuseNativeBuild) { & $env:ComSpec /d /c tools\build-native.cmd; Check-Exit 'Native build' }
        $noticePath = Join-Path (Split-Path $launcherPath) 'ChatGPTLauncherNotice.exe'
        foreach ($file in @($launcherPath, $noticePath, 'work\LocalizationData.h')) {
            if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Native build output missing: $file" }
        }
    }
    finally { Pop-Location }
    Push-Location $PSScriptRoot
    try {
        if ($Command -in 'test', 'host-contract', 'check') {
            # A standalone Rust caller must be able to use the public setup API
            # without npm, the desktop runtime, or the user's configuration.
            $hostArgs = @('--locked', '--release', '-p', 'launcher-setup-core', '--features', 'host-contract', '--example', 'setup-host-contract')
            if ($Command -eq 'check') {
                & cargo.exe clippy @hostArgs -- -D warnings
                Check-Exit 'Standalone host Clippy'
            } else {
                $env:CHATGPT_SETUP_TEST_ROOT = Join-Path $projectRoot ('work\setup-host-' + [guid]::NewGuid().ToString('N'))
                & cargo.exe run @hostArgs
                Check-Exit 'Standalone host contract'
                $env:CHATGPT_SETUP_TEST_ROOT = $previous['CHATGPT_SETUP_TEST_ROOT']
                if ($Command -eq 'host-contract') { return }
            }
            # The build script runs the TypeScript check before bundling the page.
            & npm.cmd run build; Check-Exit 'Frontend build'
            if ($Command -eq 'test') { & npm.cmd test; Check-Exit 'Frontend tests' }
            & cargo.exe fmt --all --check; Check-Exit 'Rust format'
            # Workspace feature unification enables diagnostics. Also exercise
            # the exact library feature set linked into the native controller.
            if ($Command -eq 'test') {
                & cargo.exe test --locked --release -p voice-route
                Check-Exit 'ChatRoute controller tests'
            } else {
                & cargo.exe clippy --locked --release -p voice-route --all-targets -- -D warnings
                Check-Exit 'ChatRoute controller Clippy'
            }
            & cargo.exe $Command --workspace --locked --release --features custom-protocol; Check-Exit "Rust $Command"
            if ($Command -eq 'check') {
                & cargo.exe clippy --workspace --locked --release --all-targets --features custom-protocol -- -D warnings; Check-Exit 'Clippy production'
                & cargo.exe clippy --workspace --locked --release --all-targets --all-features -- -D warnings; Check-Exit 'Clippy test features'
            }
        } elseif ($Command -eq 'dev') {
            # The development window uses Cargo's debug output and may stay open indefinitely.
            $buildLock.Dispose(); $buildLock = $null
            & npm.cmd exec -- tauri dev; Check-Exit 'Tauri dev'
        } else {
            $arguments = @('exec', '--', 'tauri', 'build', '--no-bundle', '--config', $configFile)
            if ($Command -eq 'harness') { $arguments += @('--features', 'test-harness') }
            if ($Command -eq 'prototype') { $arguments += @('--features', 'ui-prototype') }
            if ($Command -eq 'sample') { $arguments += @('--features', 'program-sample') }
            $arguments += @('--', '--locked')
            if ($Command -eq 'build') {
                # strip leaves Rust panic locations intact. Merge with the static CRT flags.
                $cargoConfig = Join-Path $projectRoot ('work\ui-assets\' + $buildId + '.cargo.toml')
                $remap = ConvertTo-Json -InputObject "--remap-path-prefix=$projectRoot=." -Compress
                [IO.File]::WriteAllText($cargoConfig, "target.x86_64-pc-windows-msvc.rustflags = [$remap]")
                $arguments += @('--config', $cargoConfig)
            }
            & npm.cmd @arguments; Check-Exit 'Tauri build'
            $directory = Join-Path $projectRoot $(switch ($Command) {
                'prototype' { 'work\ui-prototype' }
                'harness' { 'work\ui-stage1-test' }
                'sample' { 'work\ui-sample' }
                default { 'outputs' }
            })
            [IO.Directory]::CreateDirectory($directory) | Out-Null
            $outputName = if ($Command -eq 'sample') { 'ChatGPTLauncherSetup-Sample.exe' } else { 'ChatGPTLauncherSetup.exe' }
            $outputPath = Join-Path $directory $outputName
            Copy-Item -LiteralPath (Join-Path $env:CARGO_TARGET_DIR 'release\ChatGPTLauncherSetup.exe') -Destination $outputPath
            $metadata = @{
                kind=$Command
                prototype=$visualPreview
                testHarness=($visualPreview -or $Command -eq 'harness')
                assetsDirectory=('work/ui-assets/' + $buildId)
                setupSha256=(Get-FileHash -LiteralPath $outputPath -Algorithm SHA256).Hash
                launcherSha256=(Get-FileHash -LiteralPath $launcherPath -Algorithm SHA256).Hash
                noticeSha256=(Get-FileHash -LiteralPath $noticePath -Algorithm SHA256).Hash
                payloadBytes=(Get-Item -LiteralPath $launcherPath).Length
            }
            $metadataPath = if ($Command -eq 'build') { Join-Path $projectRoot 'work\ui-build.json' } else { $directory + '-build.json' }
            [IO.File]::WriteAllText($metadataPath, ($metadata | ConvertTo-Json))
            Write-Host ('Built: ' + $outputPath)
        }
    } finally { Pop-Location }
} finally {
    if ($buildLock) { $buildLock.Dispose() }
    foreach ($name in $previous.Keys) { [Environment]::SetEnvironmentVariable($name, $previous[$name], 'Process') }
}
