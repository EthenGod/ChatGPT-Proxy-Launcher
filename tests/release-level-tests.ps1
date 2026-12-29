# SPDX-License-Identifier: GPL-3.0-only
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot '..\tools\release-level.ps1')
$rejected=$false
try { New-LauncherUpdate v1.5.3 ('a'*40) @{tag='v1.5.3';level='normal';latestImportant='';extra=1} $null }
catch { $rejected=$true }
if (!$rejected) {throw 'Unexpected field accepted'}
$old=@{latestImportant='v1.5.1'}
function Test-Level([string]$Tag,[string]$Level,[string]$Last,[bool]$Ok) {
    $pass=$false
    try {
        $body=New-LauncherUpdate $Tag ('a'*40) @{tag=$Tag;level=$Level;latestImportant=$Last} $old
        $pass=$body.latestImportant -ceq $Last -and $body.tag -ceq $Tag
    } catch { if ($Ok) {throw} }
    if ($pass -ne $Ok) {throw "Level validation failed: $Tag $Level $Last"}
}
Test-Level v1.5.3 normal v1.5.1 $true
Test-Level v1.5.3 normal '' $false
Test-Level v1.5.3 normal v1.5.2 $false
Test-Level v1.5.3 important v1.5.3 $true
Test-Level v1.5.3 important v1.5.1 $false
Test-Level v1.5.3-beta.10 preview '' $true
Test-Level v1.5.3-beta.10 important v1.5.3 $false
Test-Level v1.5.3-beta.10 preview v1.5.3 $false
Test-Level v1.5.3.0-beta.1 preview v1.5.3 $false
Test-Level v1.5.3.1-beta.1 preview v1.5.3 $true
Test-Level v1.5.1.0 normal v1.5.1 $false
Test-Level v65536.0.0 normal v1.5.1 $false
Test-Level ('v1.5.3-' + ('b' * 122)) preview '' $false
Write-Host 'PASS release levels: carry forward last important fix, reject inconsistent labels, keep previews separate'

# Exercise the actual release files only in an isolated copy. The round trip must be byte exact.
$root = Split-Path $PSScriptRoot
$script = Join-Path $root 'tools/release-version.ps1'
$policy = & $script
$fixture = Join-Path $root ('work/release-level-' + [Guid]::NewGuid().ToString('N'))
$files = @('src/AppVersion.h','src/Setup.manifest','src/Launcher.manifest','src/Notice.manifest',
    'frontend/package.json','frontend/package-lock.json','frontend/Cargo.lock',
    'frontend/src-tauri/Cargo.toml','frontend/src-tauri/tauri.conf.json',
    'docs/release-upload.md','docs/release-upload.en.md','docs/release-upload.ja.md')
foreach ($name in $files + 'tools/release-level.json') {
    $target = Join-Path $fixture $name
    $null = [IO.Directory]::CreateDirectory((Split-Path $target))
    [IO.File]::Copy((Join-Path $root $name), $target)
}
$policyFile = Join-Path $fixture 'tools/release-level.json'
[IO.File]::WriteAllText($policyFile,'{"tag":"v20.30.40-rc.3","level":"preview","latestImportant":""}')
function Assert-VersionFailure([bool]$Write, [string]$Expected) {
    try { $null = & $script -ProjectRoot $fixture -Sync:$Write }
    catch { if ($_.Exception.Message.Contains($Expected)) {return}; throw }
    throw "Expected failure: $Expected"
}
Assert-VersionFailure $false 'Version differs'
$cargo = Join-Path $fixture 'frontend/src-tauri/Cargo.toml'
[IO.File]::AppendAllText($cargo,[IO.File]::ReadAllText($cargo))
Assert-VersionFailure $true 'Unexpected version fields'
[IO.File]::Copy((Join-Path $root 'frontend/src-tauri/Cargo.toml'), $cargo, $true)
if ([IO.File]::ReadAllText((Join-Path $fixture 'src/AppVersion.h')).Contains('20.30.40')) { throw 'Partial sync' }
$null = & $script -ProjectRoot $fixture -Sync
$null = & $script -ProjectRoot $fixture
$header = [IO.File]::ReadAllText((Join-Path $fixture 'src/AppVersion.h'))
if (!$header.Contains('APP_VERSION_NUMBER 20,30,40,0') -or !$header.Contains('APP_RELEASE_VERSION "20.30.40-rc.3"')) {
    throw 'Invalid preview version'
}
[IO.File]::Copy((Join-Path $root 'tools/release-level.json'), $policyFile, $true)
$null = & $script -ProjectRoot $fixture -Sync
foreach ($name in $files) {
    if ((Get-FileHash -LiteralPath (Join-Path $root $name)).Hash -cne (Get-FileHash -LiteralPath (Join-Path $fixture $name)).Hash) {
        throw "Unexpected round-trip change: $name"
    }
}
Write-Host "PASS version sync: $($policy.tag), preview, read-only drift check, duplicate field and exact round trip"
