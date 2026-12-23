# SPDX-License-Identifier: GPL-3.0-only
# Offline review of inert files. Do not invoke any program inside the fixture.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$root = Split-Path $PSScriptRoot
$tool = Join-Path $root 'work\check-companion-elevation.exe'
$review = Join-Path $root ('work\review case ' + [Guid]::NewGuid().ToString('N'))
$folder = Join-Path $review 'package'
$null = [IO.Directory]::CreateDirectory((Join-Path $folder 'sdk'))
$utf8 = [Text.UTF8Encoding]::new($false)
function Write-ReviewFile([string]$Name, [string]$Value) {
    [IO.File]::WriteAllText((Join-Path $folder $Name), $Value, $utf8)
}
function Get-ReviewHash([string]$Name) {
    (Get-FileHash -LiteralPath (Join-Path $folder $Name) -Algorithm SHA256).Hash.ToLowerInvariant()
}
function Test-ReviewResult([string]$Expected, [string]$Raw = '') {
    if (!$Raw) { $Raw = ConvertTo-Json $request -Depth 8 -Compress }
    $application = Join-Path $review 'request.json'
    [IO.File]::WriteAllText($application, $Raw, $utf8)
    $line = & $tool $application (Join-Path $review 'build.json') $folder
    if ($Expected -eq 'pending') {
        if ($LASTEXITCODE -ne 0 -or $line -cne "REVIEW REQUIRED. No permission granted. requestSha256=$((Get-FileHash -LiteralPath $application).Hash.ToLowerInvariant())") {
            throw "Expected manual review, got $line"
        }
    } elseif ($LASTEXITCODE -ne 1 -or $line -cnotlike "BLOCKED: $Expected") {
        throw "Expected rejection $Expected, got $line"
    }
}
function Update-ReviewBuild {
    $record = Join-Path $review 'build.json'
    [IO.File]::WriteAllText($record, (ConvertTo-Json $build -Depth 8 -Compress), $utf8)
    $request.buildSha256 = (Get-FileHash -LiteralPath $record).Hash.ToLowerInvariant()
}

$example = [IO.File]::ReadAllText((Join-Path $root 'docs\examples\chatroute-elevation-v1.json'))
$request = $example | ConvertFrom-Json
$schema = [IO.File]::ReadAllText((Join-Path $root 'docs\schemas\companion-elevation-v1.schema.json')) | ConvertFrom-Json
if ($schema.additionalProperties -or (Compare-Object $schema.required @($request.PSObject.Properties.Name) -CaseSensitive) -or
    (Compare-Object $schema.required @($schema.properties.PSObject.Properties.Name) -CaseSensitive) -or
    $request.operation -cnotmatch $schema.properties.operation.pattern -or $schema.properties.consent.enum -cnotcontains $request.consent) {
    throw 'Elevation schema and request disagree'
}
# Use an unrelated extension. An ID, display name or repository cannot confer privileges.
$request.id = 'org.example.relay'
$request.repositoryId = 123
$request.sourceCommit = '1'*40
$request.version = '1.0.0'
$request.worker = 'Control.exe'
$manifest = '{"entry":{"arguments":["--chain"],"path":"Control.exe","runtime":"exe","workingDirectory":"."},"id":"org.example.relay","name":"Fixture","readiness":{"mode":"signal"},"requires":["ready-file-v1"],"schemaVersion":1,"version":"1.0.0"}' + "`n"
Write-ReviewFile 'companion.json' $manifest
Write-ReviewFile 'companion.ui.json' '{"id":"org.example.relay"}'
Write-ReviewFile 'Control.exe' 'inert sample'
Write-ReviewFile 'sdk\WinDivert.dll' 'inert dependency'
Write-ReviewFile 'sdk\LICENSE' 'notice'
$build = [ordered]@{
    schemaVersion=1; repositoryId=$request.repositoryId; sourceCommit=$request.sourceCommit; tag='v1.0.0'
    id=$request.id; version=$request.version; entry='Control.exe'; entrySha256=(Get-ReviewHash 'Control.exe')
    manifestSha256=(Get-ReviewHash 'companion.json'); displaySha256=(Get-ReviewHash 'companion.ui.json')
    files=[ordered]@{'sdk/WinDivert.dll'=(Get-ReviewHash 'sdk\WinDivert.dll')}
}
Update-ReviewBuild
Test-ReviewResult 'pending'
$raw = ConvertTo-Json $request -Compress
Test-ReviewResult 'unknown-field' ('{"approved":true,' + $raw.Substring(1))
Test-ReviewResult '*' ('{"id":"org.example.other",' + $raw.Substring(1))
foreach ($field in $schema.required) {
    $copy = $raw | ConvertFrom-Json
    $copy.PSObject.Properties.Remove($field)
    Test-ReviewResult '*' (ConvertTo-Json $copy -Compress)
}
foreach ($pair in @(
    @('version','1.0.1','identity-mismatch'), @('id','org.example.other','identity-mismatch'),
    @('repositoryId',7,'identity-mismatch'), @('sourceCommit',('a'*40),'identity-mismatch'),
    @('buildSha256',('b'*64),'build-mismatch'), @('operation','run-anything','unsupported-operation'),
    @('worker','..\other.exe','worker-or-dependency-mismatch'), @('worker','tool.ps1','worker-or-dependency-mismatch'),
    @('worker','control.exe','worker-or-dependency-mismatch'), @('consent','always','unsupported-consent'),
    @('necessity','  ','missing-evidence'), @('consent','once-per-build','dedicated-worker-required')
)) {
    $copy = $raw | ConvertFrom-Json
    $copy.($pair[0]) = $pair[1]
    Test-ReviewResult $pair[2] (ConvertTo-Json $copy -Compress)
}
Write-ReviewFile 'companion.json' ($manifest.Replace('--chain','--worker'))
Test-ReviewResult 'manifest-mismatch'
$build.manifestSha256 = Get-ReviewHash 'companion.json'
Update-ReviewBuild
Test-ReviewResult 'unsafe-launch-policy'
Write-ReviewFile 'companion.json' $manifest
$build.manifestSha256 = Get-ReviewHash 'companion.json'
$request.worker = 'Relay.exe'
$request.consent = 'once-per-build'
Write-ReviewFile 'Relay.exe' 'inert sample'
$build.files['Relay.exe'] = Get-ReviewHash 'Relay.exe'
Update-ReviewBuild
Test-ReviewResult 'dedicated-worker-required'
Write-ReviewFile 'Relay.exe' 'inert helper'
$build.files['Relay.exe'] = Get-ReviewHash 'Relay.exe'
Update-ReviewBuild
Test-ReviewResult 'pending'
foreach ($name in @('Control.exe','Relay.exe','sdk\WinDivert.dll','companion.ui.json')) {
    $original = [IO.File]::ReadAllText((Join-Path $folder $name))
    Write-ReviewFile $name ($original + ' ')
    Test-ReviewResult 'package-mismatch'
    Write-ReviewFile $name $original
}
$build.files['extra.dll'] = 'a'*64
Update-ReviewBuild
Test-ReviewResult 'worker-or-dependency-mismatch'
$build.files.Remove('extra.dll')
Update-ReviewBuild
Test-ReviewResult 'pending'
Write-ReviewFile 'sdk\unlisted.dll' 'inert'
Test-ReviewResult 'unexpected-package-entry'
Move-Item -LiteralPath (Join-Path $folder 'sdk\unlisted.dll') -Destination (Join-Path $folder 'other.exe')
Test-ReviewResult 'unexpected-package-entry'
Write-Host 'PASS elevation intake: exact package, evidence, identities, duplicate and missing fields, no self-approval, separate worker and tamper checks'
