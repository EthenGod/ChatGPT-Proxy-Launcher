# SPDX-License-Identifier: GPL-3.0-only
# Maintainers only. Fetch one reviewed commit, never a mutable branch or a user-supplied URL.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{40}$')][string]$Commit,
    [switch]$Check
)
$ErrorActionPreference = 'Stop'
$repo = 'EthenGod/ChatGPT-Launcher-Verified-Programs'
$Commit = $Commit.ToLowerInvariant()
$url = "https://api.github.com/repos/$repo/contents/catalog.json?ref=$Commit"
$utf8 = [Text.UTF8Encoding]::new($false, $true)
Add-Type -AssemblyName System.Net.Http
$handler = [Net.Http.HttpClientHandler]::new()
$handler.AllowAutoRedirect = $false
$client = [Net.Http.HttpClient]::new($handler)
try {
    $client.DefaultRequestHeaders.UserAgent.ParseAdd('ChatGPT-Launcher-Maintenance/1.0')
    $client.DefaultRequestHeaders.Accept.ParseAdd('application/vnd.github.raw+json')
    $client.Timeout = [TimeSpan]::FromSeconds(20)
    $client.MaxResponseContentBufferSize = 60000
    $json = $utf8.GetString($client.GetByteArrayAsync($url).GetAwaiter().GetResult())
} finally { $client.Dispose() }
$doc = $json | ConvertFrom-Json
if ($doc.schemaVersion -ne 1 -or $doc.programs -isnot [array] -or $doc.programs.Count -gt 128) { throw 'Invalid catalog' }
$seen = @{}
foreach ($item in $doc.programs) {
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
$path = Join-Path $PSScriptRoot '..\src\VerifiedPrograms.json'
$snapshot = ('{"commit":"' + $Commit + '","catalog":' + [char]10 + $json.TrimEnd() + [char]10 + '}' + [char]10)
if ($Check) {
    if ([IO.File]::ReadAllText($path, $utf8) -cne $snapshot) { throw 'Catalog differs from the reviewed commit' }
} else {
    [IO.File]::WriteAllText($path, $snapshot, $utf8)
}
Write-Output "$repo@$Commit ($($seen.Count))"
