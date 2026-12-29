# SPDX-License-Identifier: GPL-3.0-only
# Run tests\test-build.cmd first. These are isolated fixtures, not installed apps.
[CmdletBinding()]
param(
    [ValidateSet('All', 'Launcher', 'Chain', 'Proxy', 'Json', 'Programs', 'Updates', 'Runtime')]
    [string]$Group = 'All',
    [switch]$IncludeWait
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$work = Join-Path $root 'work'
$launcher = Join-Path $root 'outputs\ChatGPTProxyLauncher.exe'

# chain-tests doubles as a child program. Never run it in an inherited protocol session.
if ($env:CGL_CONTEXT_FILE) { throw 'Run benchmarks outside a companion session.' }
if ($IncludeWait -and $Group -notin 'All', 'Chain') { throw 'Use -IncludeWait with All or Chain.' }

function Measure-ShortcutCheck {
    # Each sample gets a new process. Seed only the registry double, never HKCU.
    $program = Join-Path $work 'taskbar-tests.exe'
    $fixture = New-Item -ItemType Directory -Path (Join-Path $work ('tb-' + [guid]::NewGuid().ToString('N').Substring(0, 8)))
    & $program $fixture.FullName $launcher | Out-Null
    if ($LASTEXITCODE) { throw 'Could not prepare the isolated shortcut.' }
    $sample = @(Get-ChildItem -LiteralPath $fixture.FullName -Directory -Filter 'taskbar-tests-*')
    if ($sample.Count -ne 1) { throw 'Expected a single shortcut fixture.' }
    $path = $sample[0].FullName
    $inputs = @('--repair-once', (Join-Path $path 'ChatGPT.lnk'), (Join-Path $path 'backup\original.lnk'),
                (Join-Path $path 'launcher with spaces.exe'))
    $cold = @()
    $hit = @()
    $culture = [Globalization.CultureInfo]::InvariantCulture
    for ($i = 0; $i -lt 9; ++$i) {
        $line = & $program @inputs '-'
        if ($LASTEXITCODE -or $line -cnotmatch '^first_us=(\d+\.\d+) cycles=\d+ hit=0 com=1 digest=([0-9a-f]{64})$') {
            throw 'Expected a full Shell check.'
        }
        $cold += [double]::Parse($Matches[1], $culture)
        $digest = $Matches[2]
        $line = & $program @inputs $digest
        if ($LASTEXITCODE -or $line -cnotmatch '^first_us=(\d+\.\d+) cycles=\d+ hit=1 com=0 digest=([0-9a-f]{64})$' -or
            $Matches[2] -cne $digest) { throw 'Expected a matching shortcut with no Shell fallback.' }
        $hit += [double]::Parse($Matches[1], $culture)
    }
    $coldMs = (($cold | Sort-Object)[4] / 1000).ToString('F3', $culture)
    $hitMs = (($hit | Sort-Object)[4] / 1000).ToString('F3', $culture)
    Write-Output "SHORTCUT pairs=9 cold_p50_ms=$coldMs hit_p50_ms=$hitMs (first check in each process)"
}

# Keep each cold probe bound to this run's one isolated, managed shortcut.
function Measure-DeploymentCheck([string]$Program, [string]$Directory) {
    $sample = @(Get-ChildItem -LiteralPath $Directory -Directory -Filter 'flow-*')
    if ($sample.Count -ne 1) { throw 'Expected a single managed deployment fixture.' }
    $culture = [Globalization.CultureInfo]::InvariantCulture
    $cold = @()
    $control = @()
    for ($i = 0; $i -lt 9; ++$i) {
        foreach ($probe in '--deployment-control', '--deployment-once') {
            $line = & $Program $sample[0].FullName $probe
            if ($LASTEXITCODE -or $line -cnotmatch '^DISCOVERY first_us=(\d+\.\d+)\z') {
                throw 'Expected a verified managed deployment.'
            }
            $us = [double]::Parse($Matches[1], $culture)
            if ($probe -eq '--deployment-once') { $cold += $us } else { $control += $us }
        }
    }
    $median = (($cold | Sort-Object)[4] / 1000).ToString('F3', $culture)
    $previous = (($control | Sort-Object)[4] / 1000).ToString('F3', $culture)
    Write-Output "DISCOVERY samples=9 first_p50_ms=$median previous_link_p50_ms=$previous (new process per sample)"
}

function New-BenchmarkCase([string]$Area, [string]$Suite, [string[]]$Arguments) {
    if ($Group -eq 'All' -or $Group -eq $Area) {
        [pscustomobject]@{
            Name = $Area
            Program = Join-Path $work "$Suite-tests.exe"
            Arguments = $Arguments
        }
    }
}
$cases = @(
    New-BenchmarkCase Launcher launcher @('--benchmark-lookup')
    New-BenchmarkCase Launcher launcher @('--benchmark-arguments')
    New-BenchmarkCase Launcher launcher @('--benchmark-environment')
    New-BenchmarkCase Launcher startup-flow @($work, '--benchmark-flow')
    New-BenchmarkCase Chain chain @($work, '--benchmark-registration')
    New-BenchmarkCase Chain chain @($work, '--benchmark-context')
    New-BenchmarkCase Proxy proxy @('--benchmark')
    New-BenchmarkCase Json memory @('--benchmark-json')
    New-BenchmarkCase Programs setup-bridge-actions @($work, $launcher, '--benchmark-programs')
    New-BenchmarkCase Updates setup-bridge-actions @($work, $launcher, '--benchmark-updates')
    New-BenchmarkCase Updates update @('--benchmark')
    New-BenchmarkCase Runtime notice-perf @($work, '--benchmark')
    New-BenchmarkCase Runtime tls-route @('--bench-io')
    New-BenchmarkCase Runtime tls-route @('--bench-tcp')
    if ($IncludeWait) {
        New-BenchmarkCase Chain chain @($work, '--benchmark-drain')
        New-BenchmarkCase Chain chain @($work, '--benchmark')
    }
)
foreach ($case in $cases) {
    if (!(Test-Path -LiteralPath $case.Program -PathType Leaf) -or
        ($case.Name -in 'Programs', 'Updates' -and !(Test-Path -LiteralPath $launcher -PathType Leaf))) {
        throw "Missing $($case.Name) fixture. Run tests\test-build.cmd from the repository root."
    }
}
Push-Location -LiteralPath $root
try {
    if ($Group -in 'All', 'Launcher') { Measure-ShortcutCheck }
    foreach ($case in $cases) {
        $parameters = $case.Arguments
        if ($parameters[-1] -eq '--benchmark-flow') {
            $sample = New-Item -ItemType Directory -Path (Join-Path $work ('bench-' + [guid]::NewGuid().ToString('N').Substring(0, 8)))
            $parameters[0] = $sample.FullName
        }
        Write-Output "[$($case.Name)] $($parameters[-1])"
        & $case.Program @parameters
        if ($LASTEXITCODE) { throw "$($case.Name) benchmark failed ($LASTEXITCODE)." }
        if ($parameters[-1] -eq '--benchmark-flow') { Measure-DeploymentCheck $case.Program $parameters[0] }
    }
} finally {
    Pop-Location
}
