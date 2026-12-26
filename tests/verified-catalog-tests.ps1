# SPDX-License-Identifier: GPL-3.0-only
# Exercise the actual sync and replacement path without a network request.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$test = Join-Path $root ('work\catalog-test-' + [Guid]::NewGuid().ToString('N'))
$null = [IO.Directory]::CreateDirectory((Join-Path $test 'src'))
$null = [IO.Directory]::CreateDirectory((Join-Path $test 'tools'))
$utf8 = [Text.UTF8Encoding]::new($false, $true)
$header = Join-Path $root 'src\VerifiedPrograms.h'
Copy-Item -LiteralPath $header -Destination (Join-Path $test 'src\VerifiedPrograms.h')
$target = Join-Path $test 'src\VerifiedPrograms.json'
$script = Join-Path $test 'tools\sync-verified-programs.ps1'
$source = [IO.File]::ReadAllText((Join-Path $root 'tools\sync-verified-programs.ps1'))
$network = '$response = $client.GetAsync($url).GetAwaiter().GetResult()'
if (!$source.Contains($network)) { throw 'Review the sync transport fixture' }
$stub = @'
if ($handler.AllowAutoRedirect -or $handler.UseCookies -or $handler.UseDefaultCredentials -or
    !$handler.CheckCertificateRevocationList -or $client.MaxResponseContentBufferSize -ne 60000 -or
    $url -cne "https://api.github.com/repos/EthenGod/ChatGPT-Launcher-Verified-Programs/contents/${expectedFile}?ref=$Commit") {
    throw 'Unexpected catalog transport settings'
}
$response = [Net.Http.HttpResponseMessage]::new([Net.HttpStatusCode]$mockStatus)
$response.Content = [Net.Http.ByteArrayContent]::new($mockPayload)
'@
[IO.File]::WriteAllText($script, $source.Replace($network, $stub), $utf8)
$official = [IO.File]::ReadAllText((Join-Path $root 'src\VerifiedPrograms.json'))
$revision = ($official | ConvertFrom-Json).commit
$raw = $official.Substring($official.IndexOf([char]10) + 1)
$raw = $raw.Substring(0, $raw.Length - 2)
$mockStatus = 200
$expectedFile = 'catalog.json'
$mockPayload = $utf8.GetBytes($raw)
$review = Join-Path $test 'catalog.json'
[IO.File]::WriteAllBytes($review, $mockPayload)
$pin = (Get-FileHash -LiteralPath (Join-Path $root 'src\VerifiedPrograms.json')).Hash.ToLowerInvariant()
if ((& $script -Commit $revision -ReviewFile $review) -cne "Review only. SnapshotSha256 = $pin" -or
    [IO.File]::Exists($target)) { throw 'Review must not authorize or install a snapshot' }
[IO.File]::WriteAllText($target, 'old', $utf8)
$null = & $script -Commit $revision
$null = & $script -Commit $revision -Check
if ((Get-FileHash -LiteralPath $target).Hash -ne $pin) { throw 'Approved snapshot was not installed' }
function Assert-CatalogRejected($Ref, $Expected, [switch]$Check) {
    $before = (Get-FileHash -LiteralPath $target).Hash
    $caught = $false
    try { $null = & $script -Commit $Ref -Check:$Check }
    catch {
        if (!$_.Exception.Message.Contains($Expected)) { throw }
        $caught = $true
    }
    if (!$caught -or (Get-FileHash -LiteralPath $target).Hash -ne $before) { throw 'Rejected data changed the snapshot' }
}
foreach ($mockStatus in @(206, 301, 302, 307, 404)) { Assert-CatalogRejected $revision 'Unexpected HTTP status' }
$mockStatus = 200
Assert-CatalogRejected ('0' * 40) 'Unapproved catalog'
$mockPayload = $utf8.GetBytes($raw + ' ')
Assert-CatalogRejected $revision 'Unapproved catalog'
$mockPayload = $utf8.GetBytes('{"schemaVersion":1,"programs":[]}')
Assert-CatalogRejected $revision 'Unapproved catalog'
$mockPayload = $utf8.GetBytes($raw)
[IO.File]::AppendAllText($target, ' ', $utf8)
Assert-CatalogRejected $revision 'Local snapshot differs' -Check
$expectedFile = 'github-sources.json'
$sourceDoc = [IO.File]::ReadAllText((Join-Path $root 'src\VerifiedSources.json'))
$sourceCommit = ($sourceDoc | ConvertFrom-Json).commit
$start = $sourceDoc.IndexOf([char]10) + 1
$mockPayload = $utf8.GetBytes($sourceDoc.Substring($start, $sourceDoc.Length - 2 - $start))
$null = & $script -GitHubSources -Commit $sourceCommit
$null = & $script -GitHubSources -Commit $sourceCommit -Check
if ([IO.File]::ReadAllText((Join-Path $test 'src\VerifiedSources.json')) -cne $sourceDoc) { throw 'Source sync mismatch' }
$mockPayload = $utf8.GetBytes($raw)
try { $null = & $script -GitHubSources -Commit $sourceCommit; throw 'Fixed pin authorized sources' }
catch { if (!$_.Exception.Message.Contains('Unapproved catalog')) { throw } }
$expectedFile = 'trusted-projects.json'
$sourceDoc = [IO.File]::ReadAllText((Join-Path $root 'src\VerifiedProjects.json'))
$sourceCommit = ($sourceDoc | ConvertFrom-Json).commit
$start = $sourceDoc.IndexOf([char]10) + 1
$mockPayload = $utf8.GetBytes($sourceDoc.Substring($start, $sourceDoc.Length - 2 - $start))
$null = & $script -Projects -Commit $sourceCommit
$null = & $script -Projects -Commit $sourceCommit -Check
if ([IO.File]::ReadAllText((Join-Path $test 'src\VerifiedProjects.json')) -cne $sourceDoc) { throw 'Project sync mismatch' }
$mockPayload = $utf8.GetBytes([IO.File]::ReadAllText((Join-Path $root 'src\VerifiedSources.json')))
try { $null = & $script -Projects -Commit $sourceCommit; throw 'Source pin authorized projects' }
catch { if (!$_.Exception.Message.Contains('Unapproved catalog')) { throw } }
$expectedFile = 'settings-rules.json'
$doc = [IO.File]::ReadAllText((Join-Path $root 'src\VerifiedSettings.json'))
$rev = ($doc | ConvertFrom-Json).commit
$start = $doc.IndexOf([char]10) + 1
$mockPayload = $utf8.GetBytes($doc.Substring($start, $doc.Length - 2 - $start))
$null = & $script -Settings -Commit $rev
$null = & $script -Settings -Commit $rev -Check
$mockPayload = $utf8.GetBytes($doc)
try { $null = & $script -Settings -Commit $rev; throw 'Unexpected settings grant' }
catch { if (!$_.Exception.Message.Contains('Unapproved catalog')) { throw } }
$valid = [IO.File]::ReadAllText((Join-Path $root 'tests\settings-rules.json'))
$review = Join-Path $test 'settings-review.json'
function Test-SettingsReview([string]$Text, [bool]$Expected) {
    [IO.File]::WriteAllText($review, $Text, $utf8)
    $accepted = $false
    try {
        $null = & $script -Settings -Commit $rev -ReviewFile $review
        $accepted = $true
    } catch { if ($Expected) { throw } }
    if ($accepted -ne $Expected) { throw "Unexpected settings review result for $Text" }
}
Test-SettingsReview $valid $true
foreach ($name in @('enabled','requestElevation','constructor','pRototype','mode\n','')) {
    Test-SettingsReview ($valid.Replace('"mode"', '"' + $name + '"')) $false
}
Test-SettingsReview ($valid.Replace('"1.0.0"', '"2147483648.0.0"')) $false
Test-SettingsReview ($valid.Replace('"keys":', '"extra":false,"keys":')) $false
Test-SettingsReview ($valid.Replace('"scope"', '"Scope"')) $false
Test-SettingsReview ($valid.Replace('"rules"', '"Rules"')) $false
Test-SettingsReview ($valid.Replace('"mode"', '12')) $false
Write-Host 'PASS offline catalogs: independent pins, atomic update, redirects, partial response, wrong commit and modified bytes'
