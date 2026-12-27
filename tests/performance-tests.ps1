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
    foreach ($case in $cases) {
        $parameters = $case.Arguments
        Write-Output "[$($case.Name)] $($parameters[-1])"
        & $case.Program @parameters
        if ($LASTEXITCODE) { throw "$($case.Name) benchmark failed ($LASTEXITCODE)." }
    }
} finally {
    Pop-Location
}
