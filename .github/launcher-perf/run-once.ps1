# SPDX-License-Identifier: GPL-3.0-only
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$baseCommit = 'cca47743a5bb5319bddf67e9e23688b0ca43fbe0'
$scratch = (New-Item -ItemType Directory -Path "$env:RUNNER_TEMP\cgl").FullName
$report = (New-Item -ItemType Directory -Path "$env:RUNNER_TEMP\launcher-report").FullName
$trees = @{}
foreach ($group in 'base','links','combined') {
    $trees[$group] = Join-Path $scratch $group
    git worktree add --quiet --detach $trees[$group] $baseCommit
    if ($LASTEXITCODE) { throw "Unable to check out $group" }
}
function Stage-Patch([string]$Name) {
    $source = Join-Path $PSScriptRoot $Name
    $target = Join-Path $scratch $Name
    $text = [IO.File]::ReadAllText($source) -replace '\r(?=\n)', ''
    [IO.File]::WriteAllText($target, $text, [Text.UTF8Encoding]::new($false))
    return $target
}
$firstPatch = Stage-Patch 'shortcut.patch'
$secondPatch = Stage-Patch 'chain.patch'
foreach ($group in 'links','combined') {
    git -C $trees[$group] apply --index $firstPatch
    if ($LASTEXITCODE) { throw "Shortcut patch failed for $group" }
}
git -C $trees.combined apply --index $secondPatch
if ($LASTEXITCODE) { throw 'Chain patch failed' }
$expectedTrees = @{
    base = 'cb6654ce50a448021d9c4ab55d3969aa69f5dae3'
    links = 'ca9ecc5a23de0e65125c41d9eb89d8ea03f4e3b9'
    combined = '1f72233cc0cf10ffd84706bf61a82f1e89e57dfc'
}
foreach ($group in 'base','links','combined') {
    $tree = git -C $trees[$group] write-tree
    if ($LASTEXITCODE -or $tree -ne $expectedTrees[$group]) { throw "Unexpected tree for $group" }
    "SOURCE group=$group baseline=$baseCommit tree=$tree"
    Push-Location $trees[$group]
    try {
        cmd /d /c 'call build.cmd launcher'
        if ($LASTEXITCODE) { throw "Native build failed for $group" }
    } finally { Pop-Location }
}
$comparisonErrors = [Collections.Generic.List[string]]::new()
foreach ($group in 'links','combined') {
    $stage = (New-Item -ItemType Directory -Path (Join-Path $scratch "replay-$group")).FullName
    "COMPARISON candidate=$group pairs=24"
    try {
        & (Join-Path $PSScriptRoot 'measure.ps1') -Baseline $trees.base -Candidate $trees[$group] -Scratch $stage -Pairs 24 -CompareWorker:($group -eq 'combined')
    } catch {
        $comparisonErrors.Add("$group $($_.Exception.Message)")
        "COMPARISON_FAILED group=$group $($_.Exception.Message)"
    } finally {
        $samples = Join-Path $stage 'launcher-performance-samples.csv'
        if (Test-Path -LiteralPath $samples) {
            Move-Item -LiteralPath $samples -Destination (Join-Path $report "$group.csv")
        }
    }
}

# Existing test entry points with native MSVC objects from the same source tree.
# Only the selected launcher/shortcut/chain tests and their isolated programs are run.
foreach ($group in 'base','links','combined') {
    Push-Location $trees[$group]
    try {
        cmd /d /c 'call tools\build-native.cmd'
        if ($LASTEXITCODE) { throw "Native test dependencies failed for $group" }
        $testBuild = Get-Content tests/test-build.cmd
        $objects = $testBuild | Where-Object { $_ -match '^set "SETUP_VALUE_OBJECTS=' }
        $env:SETUP_VALUE_OBJECTS = $objects.Substring($objects.IndexOf('=') + 1).TrimEnd('"')
        $fixture = (New-Item -ItemType Directory -Path (Join-Path $scratch "regression-$group")).FullName
        foreach ($test in 'launcher-tests','taskbar-tests','companion-tests','chain-tests') {
            $compile = $testBuild | Where-Object { $_.StartsWith('cl ') -and $_.Contains("/Fe:work\$test.exe ") }
            if (@($compile).Count -ne 1) { throw "Missing native compile command for $test" }
            cmd /d /c "call tools\msvc-env.cmd && $compile"
            if ($LASTEXITCODE) { throw "Could not compile $test in $group" }
            if ($test -eq 'taskbar-tests') { & ".\work\$test.exe" $fixture "$PWD\outputs\ChatGPTProxyLauncher.exe" }
            else { & ".\work\$test.exe" $fixture }
            if ($LASTEXITCODE) { throw "$test failed in $group, exit=$LASTEXITCODE" }
            "REGRESSION group=$group test=$test status=pass"
        }
    } finally { Pop-Location }
}

if ($comparisonErrors.Count) { throw 'One or more benchmark checks failed. Completed comparisons and regression results were retained.' }
