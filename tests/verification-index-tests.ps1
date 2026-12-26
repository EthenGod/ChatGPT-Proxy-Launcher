# SPDX-License-Identifier: GPL-3.0-only
#Requires -Version 7.5
# No installed application, network or persistent signing key.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$root = Split-Path $PSScriptRoot
$tool = Join-Path $root 'tools/sign-verification-index.ps1'
$output = Join-Path $root ('work/index-test-' + [guid]::NewGuid().ToString('N'))
$null = [IO.Directory]::CreateDirectory($output)
$key = [Security.Cryptography.ECDsa]::Create([Security.Cryptography.ECCurve+NamedCurves]::nistP256)
try {
    $params = @{
        SigningKey = $key
        Catalog = 'Example/Reviewed'
        ProgramId = 'io.github.ethengod.chatroute'
    }
    $source = Get-Content "$root/src/VerifiedSources.json" -Raw | ConvertFrom-Json -AsHashtable
    $rule = $source.catalog.sources | Where-Object id -CEQ $params.ProgramId
    $build = @{
        schemaVersion = 1
        tag = 'v2.0.0'
        sourceCommit = '1' * 40
        repositoryId = $rule.repositoryId
        id = $rule.id
        version = $rule.minimumVersion
        entry = $rule.entry
        entrySha256 = '2' * 64
        manifestSha256 = $rule.launchPolicySha256
        displaySha256 = '3' * 64
        files = @{ 'sdk/WinDivert.dll' = '4' * 64 }
    }
    $item = @{
        releaseId = 1
        publishedAt = '2026-01-01T00:00:00Z'
        immutable = $true
        draft = $false
        prerelease = $false
        build = $build
    }
    $file = Join-Path $output 'verification.json'
    $info = & $tool @params -Releases @($item) -Sequence 1 -Destination $file
    $withdrawal = Join-Path $output 'withdrawal.json'
    $null = & $tool @params -Withdrawn -Sequence 2 -Destination $withdrawal
    if ($info.PublicKey -cnotmatch '^[0-9a-f]{128}$') { throw 'Unexpected public key.' }
    foreach ($path in @($file, $withdrawal)) {
        $payload = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json -AsHashtable -DateKind String
        $doc = $payload.document | ConvertFrom-Json -AsHashtable -DateKind String
        if ($doc.catalog -cne $params.Catalog -or $doc.withdrawn -ne ($path -eq $withdrawal) -or
            $doc.releases.Count -ne [int]($path -eq $file)) { throw 'Unexpected directory.' }
        if (!$key.VerifyData([Text.Encoding]::UTF8.GetBytes($payload.document),
            [Convert]::FromHexString($payload.signature), [Security.Cryptography.HashAlgorithmName]::SHA256,
            [Security.Cryptography.DSASignatureFormat]::IeeeP1363FixedFieldConcatenation)) { throw 'Invalid signature.' }
    }
    foreach ($case in @('overwrite','duplicate','mutable','preview','extra','missing','empty','zero','baseline','fixed','scope','official')) {
        $bad = $item.Clone()
        $bad.build = $build.Clone()
        $argsForTest = $params.Clone()
        $argsForTest.Releases = @($bad)
        $argsForTest.Destination = Join-Path $output "$case.json"
        switch ($case) {
            overwrite { $argsForTest.Destination = $file }
            duplicate { $argsForTest.Releases = @($item,$bad) }
            mutable { $bad.immutable = $false }
            preview { $bad.prerelease = $true }
            extra { $bad.build.extra = 'unrelated' }
            missing { $bad.build.files = @{} }
            empty { $argsForTest.Releases = @() }
            zero { $bad.build.sourceCommit = '0' * 40 }
            baseline { $bad.build.manifestSha256 = 'f' * 64 }
            fixed { $bad.build.version = '0.3.0' }
            scope { $argsForTest.ProgramId = 'example.unreviewed' }
            official { $argsForTest.Catalog = 'EthenGod/ChatGPT-Launcher-Verified-Programs' }
        }
        try { $null = & $tool @argsForTest -Sequence 3 } catch { continue }
        throw "Expected rejection of $case."
    }
    Write-Output 'PASS signed publication, withdrawal, scope, immutable build, fixed versions and overwrite protection'
} finally { $key.Dispose() }
