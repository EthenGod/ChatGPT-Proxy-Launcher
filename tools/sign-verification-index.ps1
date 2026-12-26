# SPDX-License-Identifier: GPL-3.0-only
#Requires -Version 7.5
# Only sign release evidence already checked by the directory maintainer.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][System.Security.Cryptography.ECDsa] $SigningKey,
    [Parameter(Mandatory)][string] $Catalog,
    [Parameter(Mandatory)][string] $ProgramId,
    [Parameter(Mandatory)][ValidateRange(1, 9007199254740991)][long] $Sequence,
    [System.Collections.IDictionary[]] $Releases = @(),
    [switch] $Withdrawn,
    [ValidateRange(1, 900)][int] $LifetimeSeconds = 600,
    [Parameter(Mandatory)][string] $Destination
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Assert-IndexFields([System.Collections.IDictionary] $Record, [string[]] $Names) {
    if ($Record.Count -ne $Names.Count) { throw 'Unexpected fields.' }
    foreach ($name in $Names) {
        if ($Record.Keys -cnotcontains $name) { throw "Missing $name." }
    }
}
function Assert-IndexHash($Hash) {
    if ($Hash -isnot [string] -or $Hash -cnotmatch '\A[0-9a-f]{64}\z') { throw 'Invalid digest.' }
}
if ($Catalog -cnotmatch '\A[a-zA-Z0-9][a-zA-Z0-9-]{0,38}/[a-zA-Z0-9_-][a-zA-Z0-9_.-]{0,99}\z' -or
    $Catalog.Contains('..') -or $Catalog.Contains('-/') -or
    $Catalog -eq 'EthenGod/ChatGPT-Launcher-Verified-Programs') { throw 'Invalid third-party catalogue.' }
$public = $SigningKey.ExportParameters($false)
if ($public.Curve.Oid.Value -ne '1.2.840.10045.3.1.7') { throw 'Expected a P-256 signing key.' }
$rules = Get-Content -Raw -LiteralPath "$PSScriptRoot/../src/VerifiedSources.json" | ConvertFrom-Json -AsHashtable
$rule = @($rules.catalog.sources | Where-Object { $_.id -ceq $ProgramId })
if ($rule.Count -ne 1 -or $rule[0].release.method -cne 'manifest') { throw 'No reviewed manifest policy.' }
$rule = $rule[0]
$fixed = Get-Content -Raw -LiteralPath "$PSScriptRoot/../src/VerifiedPrograms.json" | ConvertFrom-Json -AsHashtable
if ($Releases.Count -gt 8 -or ($Withdrawn.IsPresent -ne ($Releases.Count -eq 0))) {
    throw 'Supply 1 to 8 releases, or use -Withdrawn without releases.'
}
$versions = @{}
$ids = @{}
foreach ($row in $Releases) {
    Assert-IndexFields $row @('releaseId','publishedAt','immutable','draft','prerelease','build')
    $published = [DateTimeOffset]::ParseExact($row.publishedAt, "yyyy-MM-dd'T'HH:mm:ss'Z'",
        [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::AssumeUniversal)
    if ($row.publishedAt -isnot [string] -or $published -gt [DateTimeOffset]::UtcNow -or
        $row.releaseId.GetType() -notin @([int],[long]) -or $row.releaseId -lt 1 -or
        $row.releaseId -gt 9007199254740991 -or $ids.ContainsKey($row.releaseId.ToString()) -or
        $row.immutable -isnot [bool] -or !$row.immutable -or $row.draft -isnot [bool] -or $row.draft -or
        $row.prerelease -isnot [bool] -or $row.prerelease) { throw 'Expected a distinct immutable stable release.' }
    $ids[$row.releaseId.ToString()] = $true
    $build = $row.build
    Assert-IndexFields $build @('schemaVersion','repositoryId','tag','sourceCommit','id','version','entry',
        'entrySha256','manifestSha256','displaySha256','files')
    if ($build.schemaVersion.GetType() -notin @([int],[long]) -or $build.schemaVersion -ne 1 -or
        $build.repositoryId.GetType() -notin @([int],[long]) -or $build.repositoryId -ne $rule.repositoryId -or
        $build.id -cne $ProgramId -or $build.entry -cne $rule.entry -or
        $build.version -cnotmatch '\A(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)\z' -or
        [version]$build.version -lt [version]$rule.minimumVersion -or $versions.ContainsKey($build.version) -or
        $build.sourceCommit -cnotmatch '\A[0-9a-f]{40}\z' -or $build.sourceCommit -eq ('0' * 40) -or
        $build.tag -isnot [string] -or $build.tag -cnotmatch '\A[a-zA-Z0-9_-][a-zA-Z0-9_.-]{0,127}\z' -or
        $build.tag.Contains('..')) { throw 'Invalid source, component or release tag.' }
    if ($fixed.catalog.programs | Where-Object { $_.id -ceq $ProgramId -and $_.version -ceq $build.version }) {
        throw 'This version is reserved for offline verification.'
    }
    $versions[$build.version] = $true
    Assert-IndexHash $build.entrySha256
    Assert-IndexHash $build.manifestSha256
    if ($build.version -ceq $rule.minimumVersion -and $build.manifestSha256 -cne $rule.launchPolicySha256) {
        throw 'Baseline manifest does not match the reviewed policy.'
    }
    Assert-IndexHash $build.displaySha256
    Assert-IndexFields $build.files $rule.dependencies
    foreach ($path in $rule.dependencies) { Assert-IndexHash $build.files[$path] }
}

$now = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
$document = [ordered]@{
    purpose = 'launcher-directory-v1'
    catalog = $Catalog
    id = $ProgramId
    repository = $rule.repository
    repositoryId = $rule.repositoryId
    ownerId = $rule.ownerId
    launchPolicySha256 = $rule.launchPolicySha256
    sequence = $Sequence
    issuedAt = $now
    expiresAt = $now + $LifetimeSeconds
    withdrawn = $Withdrawn.IsPresent
    releases = $Releases
} | ConvertTo-Json -Compress -Depth 12
$utf8 = [Text.UTF8Encoding]::new($false, $true)
$bytes = $utf8.GetBytes($document)
if ($bytes.Length -gt 24000) { throw 'Index exceeds 24000 bytes.' }
$signature = $SigningKey.SignData($bytes, [Security.Cryptography.HashAlgorithmName]::SHA256,
    [Security.Cryptography.DSASignatureFormat]::IeeeP1363FixedFieldConcatenation)
$envelope = [ordered]@{ document = $document; signature = [Convert]::ToHexStringLower($signature) } |
    ConvertTo-Json -Compress
$path = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
$stream = [IO.File]::Open($path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
try { $stream.Write($utf8.GetBytes($envelope)) } finally { $stream.Dispose() }
[pscustomobject]@{
    PublicKey = [Convert]::ToHexStringLower([byte[]]($public.Q.X + $public.Q.Y))
    Sequence = $Sequence
    ExpiresAt = $now + $LifetimeSeconds
}
