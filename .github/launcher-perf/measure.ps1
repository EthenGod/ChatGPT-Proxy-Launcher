# SPDX-License-Identifier: GPL-3.0-only
param(
    [Parameter(Mandatory)][string]$Baseline,
    [Parameter(Mandatory)][string]$Candidate,
    [Parameter(Mandatory)][string]$Scratch,
    [ValidateRange(2, 100)][int]$Pairs = 24,
    [switch]$CompareWorker
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Join-Path (Resolve-Path -LiteralPath $Scratch).Path ('launcher-perf-' + [Guid]::NewGuid().ToString('N').Substring(0,12))
[IO.Directory]::CreateDirectory($root) | Out-Null
$localPackage = 'OpenAI.Codex_2.0.0.0_x64__2p2nqsd0c76g0'
$stalePackage = 'OpenAI.Codex_1.0.0.0_x64__2p2nqsd0c76g0'
$fixtureArgs = '--fixture-window "中文 空格" "" "&|%PATH%"'
$tools = Join-Path $PSScriptRoot 'build.cmd'
$probe = Join-Path $root 'probe.exe'
$observer = Join-Path $root 'observer.exe'
$programs = @{ A = (Join-Path $root 'base-launch.exe'); B = (Join-Path $root 'test-launch.exe') }
$programs['W'] = $programs['A']
$rows = [Collections.Generic.List[object]]::new()
$freq = [Diagnostics.Stopwatch]::Frequency

function Build-Fixture([string]$Source, [string]$Target, [string]$Kind) {
    $tree = (Resolve-Path -LiteralPath $Source).Path
    $log = "$Target.build.log"
    & $tools $tree $PSScriptRoot $Target $Kind *> $log
    if ($LASTEXITCODE -ne 0) { throw "Fixture build failed. $([IO.File]::ReadAllText($log))" }
}
Build-Fixture $Baseline $programs.A launcher
Build-Fixture $Candidate $programs.B launcher
Build-Fixture $Baseline $probe probe
Build-Fixture $Baseline $observer observer

function New-StartInfo([string]$Program, [string]$Arguments, [string]$Trial) {
    $info = [Diagnostics.ProcessStartInfo]::new($Program, $Arguments)
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.WorkingDirectory = $Trial
    $info.EnvironmentVariables.Clear()
    $info.EnvironmentVariables['SystemRoot'] = $env:SystemRoot
    $info.EnvironmentVariables['TEMP'] = Join-Path $Trial 'tmp'
    $info.EnvironmentVariables['TMP'] = $info.EnvironmentVariables['TEMP']
    $info.EnvironmentVariables['CGL_PERF_TRIAL'] = $Trial
    return $info
}
function Start-Fixture([string]$Program, [string]$Arguments, [string]$Trial, [bool]$Worker, [bool]$ObserveTree = $false, [bool]$Report = $false) {
    if ($ObserveTree) {
        $info = New-StartInfo $observer ('"' + $Program + '" ' + $Arguments) $Trial
        $info.EnvironmentVariables['CGL_PERF_PROGRAM'] = $Program
    } else {
        $info = New-StartInfo $Program $Arguments $Trial
    }
    if ($Worker) { $info.EnvironmentVariables['CGL_PERF_WORKER'] = '1' }
    if ($Report) { $info.EnvironmentVariables['CGL_PERF_REPORT'] = '1' }
    $p = [Diagnostics.Process]::Start($info)
    if ($null -eq $p) { throw 'Could not start fixture' }
    try {
        if (!$p.WaitForExit(30000)) { throw 'Fixture exceeded its test deadline' }
        @{ Code = $p.ExitCode }
    } finally { $p.Dispose() }
}
function Read-Stamps([string]$Path, [int]$Count) {
    $limit = [Diagnostics.Stopwatch]::StartNew()
    while (![IO.File]::Exists($Path) -and $limit.ElapsedMilliseconds -lt 10000) {
        [Threading.Thread]::Sleep(2)
    }
    if (![IO.File]::Exists($Path)) { throw "Missing fixture observation $([IO.Path]::GetFileName($Path))" }
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -ne 8 * $Count) { throw 'Wrong fixture observation length' }
    for ($i = 0; $i -lt $Count; ++$i) { [BitConverter]::ToInt64($bytes, 8 * $i) }
}
function Write-Json([string]$Path, [object]$Value) {
    [IO.File]::WriteAllText($Path, (ConvertTo-Json -InputObject $Value -Depth 12 -Compress), [Text.UTF8Encoding]::new($false))
}
function Add-RegistryFixture([string]$Trial, [string]$State, [bool]$ShortBudget) {
    $registry = Join-Path $State 'CompanionRegistry'
    $extensions = Join-Path $Trial 'extensions'
    [IO.Directory]::CreateDirectory($registry) | Out-Null
    [IO.Directory]::CreateDirectory($extensions) | Out-Null
    $limit = if ($ShortBudget) { 1000 } else { 10000 }
    Write-Json (Join-Path $State 'companion-policy.json') @{ schemaVersion = 1; budgetMs = $limit; feedback = 'quiet' }
    foreach ($index in 0..2) {
        $id = "org.example.fixture-$index"
        $exe = "addon-$index.exe"
        $manifest = Join-Path $extensions "$id.json"
        Copy-Item -LiteralPath $probe -Destination (Join-Path $extensions $exe)
        $value = @{
            schemaVersion = 1; id = $id; name = "Fixture $index"; version = '1.0.0'; requires = @()
            entry = @{ runtime = 'exe'; path = $exe; arguments = @('--fixture-addon', "$index"); window = 'hidden' }
            readiness = @{ mode = 'exit-code'; timeoutMs = 3000 }
        }
        if ($index -eq 0 -and $ShortBudget) { $value.entry.arguments += '--linger' }
        if ($index -eq 2) { $value.dependsOn = @(@{id = 'org.example.fixture-0'}) }
        Write-Json $manifest $value
        Write-Json (Join-Path $registry "$id.json") @{
            schemaVersion = 1; managedBy = 'ChatGPTProxyLauncher'; id = $id; manifestPath = $manifest; overrides = @{}
        }
    }
}
function Milliseconds([long]$From, [long]$To) {
    if ($From -le 0 -or $To -lt $From) { throw 'Unordered QPC observation' }
    [Math]::Round(($To - $From) * 1000.0 / $freq, 4)
}
function Sample([string]$Scenario, [string]$Group, [int]$Round, [string]$Comparison) {
    $trial = Join-Path $root "$Comparison-$Scenario-$Group-$Round"
    $app = Join-Path $trial "$localPackage\app"
    $programDir = Join-Path $trial 'programs'
    $state = Join-Path $trial 'local\ChatGPTProxyLauncher'
    foreach ($d in $app, $programDir, $state, (Join-Path $trial 'tmp')) { [IO.Directory]::CreateDirectory($d) | Out-Null }
    [IO.File]::WriteAllText((Join-Path $trial 'launcher-perf-fixture'), 'fixture')
    $chat = Join-Path $app 'ChatGPT.exe'
    if ($Scenario -eq 'main-failure') { [IO.File]::WriteAllText($chat, 'intentional invalid EXE') }
    else { Copy-Item -LiteralPath $probe -Destination $chat }
    $program = $programs[$Group]
    $link = Join-Path $programDir 'ChatGPT.lnk'
    $oldHash = ''
    if ($Scenario -in 'stable','stale') {
        $target = if ($Scenario -eq 'stable') { $program } else { Join-Path $trial "$stalePackage\app\ChatGPT.exe" }
        if ((Start-Fixture $probe ('--make-link "' + $target + '"') $trial $false).Code) { throw 'Could not make fixture shortcut' }
        $oldHash = (Get-FileHash -LiteralPath $link).Hash
    }
    $registered = $Scenario -in 'chain','explicit','main-failure','worker-busy','worker-budget','worker-legacy'
    if ($registered) { Add-RegistryFixture $trial $state ($Scenario -eq 'worker-budget') }
    if ($Scenario -eq 'worker-legacy') {
        $startup = Join-Path $state 'StartupApps'
        [IO.Directory]::CreateDirectory($startup) | Out-Null
        Copy-Item -LiteralPath $probe -Destination (Join-Path $startup 'legacy-probe.exe')
        $target = Join-Path $trial 'extensions\addon-0.exe'
        if ((Start-Fixture $probe ('--make-duplicate "' + $target + '"') $trial $false).Code) {
            throw 'Could not create duplicate link fixture'
        }
    }
    $arguments = $fixtureArgs
    $receipt = Join-Path $trial 'result.json'
    if ($Scenario -in 'explicit','main-failure') {
        $arguments = '--launcher-chain --feedback quiet --result "' + $receipt + '" -- ' + $fixtureArgs
    }
    $regression = $Scenario -like 'worker-*'
    $holder = $null
    try {
        if ($Scenario -eq 'worker-busy') {
            $holder = [Diagnostics.Process]::Start((New-StartInfo $program '--fixture-hold-lock' $trial))
            $null = Read-Stamps (Join-Path $trial 'lock.bin') 1
        }
        $process = Start-Fixture $program $arguments $trial ($Group -eq 'W') $true $regression
        $expectedCode = if ($Scenario -eq 'main-failure') { 50 } else { 0 }
        if ($process.Code -ne $expectedCode) { throw "Fixture or observer exit $($process.Code) for $Scenario/$Group" }
        $tree = @(Read-Stamps (Join-Path $trial 'tree.bin') 6)
        $launch = @(Read-Stamps (Join-Path $trial 'launcher.bin') 16)
    } finally {
        if ($null -ne $holder) {
            [IO.File]::WriteAllText((Join-Path $trial 'release-lock'), 'release')
            try {
                if (!$holder.WaitForExit(11000) -or $holder.ExitCode -ne 0) { throw 'Fixture lock holder did not exit normally' }
            } finally { $holder.Dispose() }
        }
    }
    if ($Scenario -eq 'main-failure') {
        if ($tree[5] -ne 1) { throw 'Main failure created an unexpected descendant' }
        $report = [IO.File]::ReadAllText($receipt) | ConvertFrom-Json
        if ($process.Code -ne 50 -or $report.exitCode -ne 50 -or $report.chatgpt.processCreated -or
            $report.chatgpt.nativeError -eq 0 -or $report.chainStatus -ne 'not-started' -or
            @($report.entries).Count -ne 0 -or $launch[3] -eq 0 -or $launch[4] -ne 0 -or
            $launch[10] -ne 0 -or $launch[12] -ne 0) { throw 'Main failure must leave the entire chain unstarted' }
        return
    }
    if ($process.Code -ne 0 -or $launch[4] -le 0 -or $launch[2] -gt $launch[3]) {
        throw "Unexpected launcher result ($Comparison/$Scenario/$Group, round $Round, exit $($process.Code))"
    }
    $window = @(Read-Stamps (Join-Path $trial 'window.bin') 2)
    $expectedWorker = [int]($Group -eq 'W' -and $registered -and $Scenario -ne 'explicit')
    if ($launch[12] -ne $expectedWorker) { throw 'Unexpected worker count' }
    $chain = $launch
    $workerCommit = 0
    $workerCpu = 0
    if ($expectedWorker) {
        $chain = @(Read-Stamps (Join-Path $trial 'worker.bin') 16)
        $workerCommit = $chain[9]
        $workerCpu = $chain[8]
    }
    $expectedProcesses = 2 + $expectedWorker + $chain[10]
    $completeTree = $tree[5] -ge $expectedProcesses
    if (!$completeTree -and $Round -eq 0) {
        "JOB_ACCOUNTING_INCOMPLETE scenario=$Scenario group=$Group observed=$($tree[5]) expected=$expectedProcesses"
    }
    if ($regression) {
        $details = [IO.File]::ReadAllText((Join-Path $trial 'chain-report.json')) | ConvertFrom-Json
        if ($chain[13] -ne 10 -or $details.exitCode -ne 10) { throw 'Expected a guarded partial or busy chain' }
        switch ($Scenario) {
            'worker-busy' {
                if ($details.chainStatus -ne 'skipped-busy' -or @($details.entries).Count -ne 0 -or $chain[10] -ne 0) {
                    throw 'A locked chain dispatched a program'
                }
            }
            'worker-budget' {
                $statuses = $details.entries.status -join ','
                if ($statuses -ne 'timeout-running,skipped-budget,skipped-dependency' -or $chain[10] -ne 1) {
                    throw "Budget or prerequisite handling changed: $statuses"
                }
                $null = Read-Stamps (Join-Path $trial 'addon-0.bin') 2
            }
            'worker-legacy' {
                if ($chain[10] -ne 4 -or $chain[14] -le 0 -or $chain[14] -gt $chain[15] -or
                    @($details.entries | Where-Object code -eq legacy-entry-conflict).Count -ne 1 -or
                    @($details.entries | Where-Object status -eq completed).Count -ne 3) {
                    throw 'Legacy ordering or duplicate handling changed'
                }
                $null = Read-Stamps (Join-Path $trial 'legacy.bin') 1
            }
        }
        return
    }
    if ($chain[10] -ne (3 * [int]$registered) -or $chain[13] -ne 0 -or $chain[6] -le 0) {
        throw 'Unexpected companion dispatch result'
    }
    $serialWait = $null
    $criticalPathWait = $null
    if ($registered) {
        $marks = @(0..2 | ForEach-Object { ,@(Read-Stamps (Join-Path $trial "addon-$_.bin") 2) })
        if ($marks[2][0] -lt $marks[0][1] -or $marks[1][0] -lt $marks[0][1] -or $marks[2][0] -lt $marks[1][1]) {
            throw 'The registered graph did not follow its serial order and prerequisite readiness'
        }
        $work0 = Milliseconds $marks[0][0] $marks[0][1]
        $work1 = Milliseconds $marks[1][0] $marks[1][1]
        $work2 = Milliseconds $marks[2][0] $marks[2][1]
        $serialWait = $work0 + $work1 + $work2
        $criticalPathWait = [Math]::Max($work0 + $work2, $work1)
    }
    if ($Scenario -eq 'explicit') {
        $report = [IO.File]::ReadAllText($receipt) | ConvertFrom-Json
        if ($report.exitCode -ne 0 -or !$report.chatgpt.processCreated -or $report.chainStatus -ne 'completed' -or
            (@($report.entries | Where-Object status -eq completed).Count -ne 3)) { throw 'Explicit chain receipt changed' }
        return
    }
    $backup = Join-Path $state 'TaskbarShortcut.original.lnk'
    if ($Scenario -in 'stable','stale') {
        if ((Start-Fixture $probe ('--verify-link "' + $program + '"') $trial $false).Code) { throw 'Shortcut metadata changed incorrectly' }
        if ($Scenario -eq 'stable' -and ((Test-Path -LiteralPath $backup) -or $launch[11] -or
            (Get-FileHash -LiteralPath $link).Hash -ne $oldHash)) { throw 'Stable shortcut was modified' }
        if ($Scenario -eq 'stale' -and ($launch[11] -ne 1 -or (Get-FileHash -LiteralPath $backup).Hash -ne $oldHash)) {
            throw 'Stale shortcut did not retain its original backup'
        }
    }
    if ($Round -gt 0) {
        $rows.Add([pscustomobject][ordered]@{
            comparison = $Comparison; scenario = $Scenario; group = $Group; round = $Round
            entryMs = (Milliseconds $tree[0] $launch[0])
            repairMs = (Milliseconds $launch[1] $launch[2])
            mainCreateStartMs = (Milliseconds $tree[0] $launch[3])
            mainCreateCallMs = (Milliseconds $launch[3] $launch[4])
            mainCreatedMs = (Milliseconds $tree[0] $launch[4])
            windowReadyMs = (Milliseconds $tree[0] $window[1])
            launcherExitMs = (Milliseconds $tree[0] $tree[1])
            treeExitObservedMs = $(if ($completeTree) { Milliseconds $tree[0] $tree[2] })
            treeCpuMs = $(if ($completeTree) { $tree[3] / 10000.0 })
            treePeakCommitMiB = $(if ($completeTree -and $tree[4] -gt 0) { $tree[4] / 1MB })
            treeProcessCount = $tree[5]
            firstCompanionMs = $(if ($chain[5]) { Milliseconds $tree[0] $chain[5] })
            chainEndMs = (Milliseconds $tree[0] $chain[6])
            workloadSerialWaitMs = $serialWait
            workloadCriticalPathWaitMs = $criticalPathWait
            launcherCpuMs = ($launch[8] / 10000.0)
            workerCpuMs = ($workerCpu / 10000.0)
            totalLauncherCpuMs = (($launch[8] + $workerCpu) / 10000.0)
            launcherPeakCommitMiB = ($launch[9] / 1MB)
            workerPeakCommitMiB = ($workerCommit / 1MB)
            workerCount = $launch[12]
        })
    }
}
$scenarios = @('none','stable','stale','chain')
$samples = Join-Path $Scratch 'launcher-performance-samples.csv'
foreach ($round in 0..$Pairs) {
    for ($index = 0; $index -lt $scenarios.Count; ++$index) {
        $order = if (($round + $index) % 2) { 'B','A' } else { 'A','B' }
        foreach ($group in $order) { Sample $scenarios[$index] $group $round path }
    }
}
$rows | Export-Csv -NoTypeInformation -LiteralPath $samples
foreach ($group in 'A','B') {
    Sample explicit $group 0 regression
    Sample main-failure $group 0 regression
}
if ($CompareWorker) {
    foreach ($group in 'A','W') {
        foreach ($scenario in 'explicit','main-failure','worker-busy','worker-budget','worker-legacy') {
            Sample $scenario $group 0 worker-regression
        }
    }
    $workerScenarios = @('none','chain')
    foreach ($round in 0..$Pairs) {
        for ($index = 0; $index -lt $workerScenarios.Count; ++$index) {
            $order = if (($round + $index) % 2) { 'W','A' } else { 'A','W' }
            foreach ($group in $order) { Sample $workerScenarios[$index] $group $round worker }
        }
    }
    $rows | Export-Csv -NoTypeInformation -LiteralPath $samples
}
'PASS: normal entry, forwarded arguments, substitute window, shortcut repair, prerequisite readiness, explicit receipt, and main failure'
if ($CompareWorker) { 'PASS: worker no-work gate, explicit receipt, main failure, chain lock, budget, and legacy order and deduplication' }
foreach ($group in ($rows | Group-Object comparison,scenario,group)) {
    $metrics = [ordered]@{ group = $group.Name; n = $group.Count }
    foreach ($field in 'repairMs','mainCreatedMs','windowReadyMs','launcherExitMs','firstCompanionMs','chainEndMs','workloadSerialWaitMs','workloadCriticalPathWaitMs','launcherCpuMs','workerCpuMs','totalLauncherCpuMs','launcherPeakCommitMiB','workerPeakCommitMiB','treeExitObservedMs','treeCpuMs','treePeakCommitMiB','treeProcessCount') {
        $values = @($group.Group | ForEach-Object {
            $value = $_.PSObject.Properties[$field].Value
            if ($null -ne $value -and ![string]::IsNullOrEmpty([string]$value)) {
                [double]$value
            }
        } | Sort-Object)
        if ($values.Count -ne $group.Count) { continue }
        $mid = [int][Math]::Floor($values.Count / 2)
        $median = if ($values.Count % 2) { $values[$mid] } else { ($values[$mid - 1] + $values[$mid]) / 2 }
        $metrics[$field] = @([Math]::Round($median, 4), [Math]::Round($values[[int][Math]::Ceiling(0.95 * $values.Count) - 1], 4))
    }
    ConvertTo-Json -Compress -InputObject $metrics
}
