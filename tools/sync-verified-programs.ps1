# SPDX-License-Identifier: GPL-3.0-only
# Only -ReviewFile computes a new pin, from an independently reviewed local copy.
# Downloads can never approve themselves or change the trusted digest.
[CmdletBinding(DefaultParameterSetName='Sync')]
param(
    [Parameter(Mandatory)][ValidatePattern('\A[0-9a-fA-F]{40}\z')][string]$Commit,
    [Parameter(ParameterSetName='Sync')][switch]$Check,
    [switch]$GitHubSources,
    [switch]$Projects,
    [switch]$Settings,
    [Parameter(ParameterSetName='Review', Mandatory)][string]$ReviewFile
)
$ErrorActionPreference = 'Stop'
$repo = 'EthenGod/ChatGPT-Launcher-Verified-Programs'
$Commit = $Commit.ToLowerInvariant()
if (($Settings -and $GitHubSources) -or ($Projects -and ($Settings -or $GitHubSources))) { throw 'Choose one catalog' }
$fileName = if ($Projects) { 'trusted-projects.json' } elseif ($Settings) { 'settings-rules.json' } elseif ($GitHubSources) { 'github-sources.json' } else { 'catalog.json' }
$pinName = if ($Projects) { 'ProjectSnapshotSha256' } elseif ($Settings) { 'SettingsSnapshotSha256' } elseif ($GitHubSources) { 'SourceSnapshotSha256' } else { 'SnapshotSha256' }
$localName = if ($Projects) { 'VerifiedProjects.json' } elseif ($Settings) { 'VerifiedSettings.json' } elseif ($GitHubSources) { 'VerifiedSources.json' } else { 'VerifiedPrograms.json' }
$utf8 = [Text.UTF8Encoding]::new($false, $true)
function Get-CatalogDigest([byte[]]$Bytes) {
    $hash = [Security.Cryptography.SHA256]::Create()
    try { [BitConverter]::ToString($hash.ComputeHash($Bytes)).Replace('-', '').ToLowerInvariant() }
    finally { $hash.Dispose() }
}
function Read-PublicCatalog {
    Add-Type -AssemblyName System.Net.Http
    $handler = [Net.Http.HttpClientHandler]::new()
    $handler.AllowAutoRedirect = $false
    $handler.UseCookies = $false
    $handler.UseDefaultCredentials = $false
    $handler.CheckCertificateRevocationList = $true
    $client = [Net.Http.HttpClient]::new($handler)
    try {
        $client.DefaultRequestHeaders.UserAgent.ParseAdd('ChatGPT-Launcher-Maintenance/1.0')
        $client.DefaultRequestHeaders.Accept.ParseAdd('application/vnd.github.raw+json')
        $client.Timeout = [TimeSpan]::FromSeconds(20)
        $client.MaxResponseContentBufferSize = 60000
        $url = "https://api.github.com/repos/$repo/contents/${fileName}?ref=$Commit"
        $response = $client.GetAsync($url).GetAwaiter().GetResult()
        try {
            if ([int]$response.StatusCode -ne 200) { throw "Unexpected HTTP status $([int]$response.StatusCode)" }
            return ,$response.Content.ReadAsByteArrayAsync().GetAwaiter().GetResult()
        } finally { $response.Dispose() }
    } finally { $client.Dispose() }
}
if ($ReviewFile) {
    $source = Get-Item -LiteralPath $ReviewFile
    if ($source.Length -gt 60000) { throw 'Catalog too large' }
    $bytes = [IO.File]::ReadAllBytes($source.FullName)
} else {
    $bytes = Read-PublicCatalog
}
# Preserve every byte including whitespace. The pin covers both the commit and catalog.
$json = $utf8.GetString($bytes)
$snapshot = $utf8.GetBytes('{"commit":"' + $Commit + '","catalog":' + [char]10 + $json + '}' + [char]10)
$pin = Get-CatalogDigest $snapshot
if (!$ReviewFile) {
    $header = [IO.File]::ReadAllText((Join-Path $PSScriptRoot '..\src\VerifiedPrograms.h'))
    if (!$header.Contains('inline constexpr wchar_t ' + $pinName + '[] = L"' + $pin + '";')) {
        throw 'Unapproved catalog or commit. Snapshot unchanged.'
    }
}
$doc = $json | ConvertFrom-Json
$field = if ($Settings) { 'rules' } elseif ($GitHubSources -or $Projects) { 'sources' } else { 'programs' }
if ($doc.schemaVersion -ne 1 -or $doc.$field -isnot [array] -or $doc.$field.Count -gt 128) { throw 'Invalid catalog' }
if ($Settings -and ($doc -isnot [pscustomobject] -or ($doc.schemaVersion -isnot [int] -and $doc.schemaVersion -isnot [long]) -or
    ($doc.PSObject.Properties.Name | Where-Object { $_ -cnotin 'schemaVersion','rules' }))) { throw 'Invalid settings catalog' }
$seen = @{}
foreach ($item in $doc.$field) {
    if ($Settings) {
        $key = "$($item.scope)/$($item.id)@$($item.version)"
        if ($item -isnot [pscustomobject] -or $seen.ContainsKey($key) -or
            ($item.PSObject.Properties.Name | Where-Object { $_ -cnotin 'scope','id','version','policySha256','keys' }) -or
            $item.scope -isnot [string] -or $item.scope -cnotin 'fixed','github' -or
            $item.id -isnot [string] -or $item.id -cnotmatch '\A(?=.{3,128}\z)(?=[^.]*\.)[a-z][a-z0-9]*([.-][a-z0-9]+)+\z' -or
            $item.version -isnot [string] -or $item.version -cnotmatch '\A(0|[1-9][0-9]{0,9})(\.(0|[1-9][0-9]{0,9})){2}\z' -or
            $item.policySha256 -isnot [string] -or $item.policySha256 -cnotmatch '\A[a-f0-9]{64}\z' -or
            $item.keys -isnot [array] -or !$item.keys.Count -or $item.keys.Count -gt 32) {
            throw 'Invalid settings rule'
        }
        $null = [version]$item.version
        $allowed = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        foreach ($name in $item.keys) {
            if ($name -isnot [string] -or $name -cnotmatch '\A[a-z][A-Za-z0-9_]{0,47}\z' -or
                $name -imatch '\A(requestElevation|priority|entry|arguments|hostPath|workingDirectory|runtime|command|executable|dependsOn|constructor|prototype)\z' -or
                !$allowed.Add($name)) { throw 'Invalid settings key' }
        }
        $seen[$key] = $true
        continue
    }
    if ($GitHubSources -or $Projects) {
        if ($item.type -cne 'github' -or !$item.id -or $seen.ContainsKey($item.id) -or
            $item.launchPolicySha256 -cnotmatch '^[0-9a-f]{64}$' -or $item.release.method -cnotin 'assets','manifest') {
            throw 'Invalid or duplicate source'
        }
        $seen[$item.id] = $true
        continue
    }
    $key = "$($item.id)@$($item.version)"
    if ($seen.ContainsKey($key) -or $item.id -cnotmatch '^(?=.{3,128}$)(?=.*\.)[a-z][a-z0-9]*([.-][a-z0-9]+)+$' -or
        !$item.name -or !$item.developer -or $item.projectUrl -notmatch '^https://' -or $item.source -notmatch '^https://' -or
        $item.version -notmatch '^(0|[1-9][0-9]{0,9})(\.(0|[1-9][0-9]{0,9})){2}$' -or $item.entry -notmatch '^[\w -]+\.exe$' -or
        $item.files -isnot [pscustomobject] -or @($item.files.psobject.Properties).Count -gt 8) { throw 'Invalid or duplicate program' }
    $seen[$key] = $true
    foreach ($digest in @($item.entrySha256, $item.displaySha256, $item.manifestSha256)) {
        if ($digest -isnot [string] -or $digest -cnotmatch '^[0-9a-f]{64}$') { throw 'Invalid program digest' }
    }
    foreach ($file in $item.files.psobject.Properties) {
        if ($file.Name.Contains('..') -or $file.Name.Length -gt 256 -or $file.Name -notmatch '^([\w-]+/)*[\w-][\w.-]*$' -or $file.Value -cnotmatch '^[0-9a-f]{64}$') { throw 'Invalid dependency' }
    }
}
if ($ReviewFile) {
    Write-Output "Review only. $pinName = $pin"
    return
}
$path = Join-Path $PSScriptRoot "..\src\$localName"
if ($Check) {
    if ((Get-CatalogDigest ([IO.File]::ReadAllBytes($path))) -cne $pin) { throw 'Local snapshot differs from the approved catalog' }
} else {
    $temp = "$path.$([Guid]::NewGuid().ToString('N')).tmp"
    $file = [IO.File]::Open($temp, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
    try { $file.Write($snapshot, 0, $snapshot.Length); $file.Flush($true) } finally { $file.Dispose() }
    if ([IO.File]::Exists($path)) { [IO.File]::Replace($temp, $path, [NullString]::Value) }
    else { [IO.File]::Move($temp, $path) }
}
Write-Output "$repo@$Commit ($($seen.Count))"
