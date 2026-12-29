# SPDX-License-Identifier: GPL-3.0-only
# Build, test, and prepare local upload files. Does not publish or change user startup.
[CmdletBinding()]
param([switch]$TestPackage)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$projectRoot = $PSScriptRoot
. (Join-Path $projectRoot 'tools\release-level.ps1')
$policy = & (Join-Path $projectRoot 'tools\release-version.ps1')
$releaseVersion = $policy.tag.Substring(1)
$releaseDir = Join-Path $projectRoot "Releases\$($policy.tag)"
$archive = Join-Path $projectRoot "Releases\.evidence\$($policy.tag)"

# Check early, then repeat immediately before committing local output.
function Get-ReleaseCommit {
    if ((Test-Path -LiteralPath $releaseDir) -or (Test-Path -LiteralPath $archive)) {
        throw 'Release files or evidence already exist. Never replace published files.'
    }
    $commit = git rev-parse --verify HEAD
    if ($LASTEXITCODE -or $commit -cnotmatch '^[0-9a-f]{40}$') { throw 'Missing release commit.' }
    $changes = git status --porcelain --untracked-files=normal
    if ($LASTEXITCODE -or $changes) { throw 'Commit the release sources before packaging.' }
    $tag = git tag --list $policy.tag
    if ($LASTEXITCODE) { throw 'Unable to inspect release tag.' }
    if ($tag) {
        $target = git rev-list -n 1 "refs/tags/$tag"
        if ($LASTEXITCODE -or $target -cne $commit) { throw 'Release tag points to a different commit.' }
    }
    $commit
}

function Get-Sha256([string]$Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Write-SourceZip([string]$Path, [System.Collections.IDictionary]$Files) {
    $zip = [IO.Compression.ZipFile]::Open($Path, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($name in $Files.Keys) {
            [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $Files[$name], $name,
                [IO.Compression.CompressionLevel]::Optimal) | Out-Null
        }
    } finally { $zip.Dispose() }
}

Push-Location $projectRoot
try {
    $hasRoute = !!$env:CHATGPT_CHATROUTE_PACKAGE
    $sourceCommit = '0' * 40
    $previous = $null
    if (!$TestPackage) {
        $sourceCommit = Get-ReleaseCommit
        $stableTags = @(git tag --merged HEAD --sort=-v:refname --list 'v*' | Where-Object {
            $_ -cmatch '\Av[0-9]+(?:\.[0-9]+){2,3}\z' -and $_ -cne "v$releaseVersion"
        })
        if ($LASTEXITCODE -or !$stableTags.Count) { throw 'Fetch the previous release tags first.' }
        $prior = $stableTags[0]
        if ([version]$prior.Substring(1) -gt [version]'1.4.2') {
            $previous = (git show ($prior + ':tools/release-level.json') | Out-String) | ConvertFrom-Json
            if ($LASTEXITCODE -or $previous.tag -cne $prior) { throw 'Invalid previous release policy.' }
        }
    }
    $update = New-LauncherUpdate "v$releaseVersion" $sourceCommit $policy $previous

    # Generate before taking source hashes; the downloader contains the same catalog subset as the EXEs.
    & (Join-Path $projectRoot 'tools\locales.ps1') -Generate -ProjectRoot $projectRoot
    $sourceNames = @(& (Join-Path $projectRoot 'tools/release-sources.ps1') -ProjectRoot $projectRoot)
    if (!$TestPackage) {
        $tracked = @(git -c core.quotepath=false ls-tree -r --name-only $sourceCommit)
        if ($LASTEXITCODE -or !$tracked.Count) { throw 'Cannot verify the source tree.' }
        $unknown = Compare-Object $tracked $sourceNames -CaseSensitive | Where-Object SideIndicator -eq '=>'
        if ($unknown) { throw 'The source allowlist includes files outside the release commit.' }
    }
    $sources = [ordered]@{}
    $sourceHashes = @{}
    foreach ($name in $sourceNames) {
        $path = Join-Path $projectRoot $name
        $sources.Add('ChatGPTLauncher-source/' + $name, $path)
        $sourceHashes[$name] = Get-Sha256 $path
    }

    & $env:ComSpec /d /c tests\analyze.cmd
    if ($LASTEXITCODE -ne 0) { throw ('Static analysis failed with exit code ' + $LASTEXITCODE + '. No release files updated.') }
    & $env:ComSpec /d /c tests\test-build.cmd
    if ($LASTEXITCODE -ne 0) { throw ('Build/tests failed with exit code ' + $LASTEXITCODE + '. No release files updated.') }
    foreach ($name in $sourceNames) {
        if ((Get-Sha256 (Join-Path $projectRoot $name)) -ne $sourceHashes[$name]) {
            throw ('Source changed during build: ' + $name + '. Run release.cmd again.')
        }
    }

    # Unique staging directories are kept for inspection; no bulk deletion or cleanup.
    $stage = Join-Path $projectRoot ('work\release-stage-' + [Guid]::NewGuid().ToString('N'))
    [IO.Directory]::CreateDirectory($stage) | Out-Null
    $binaryNames = @('ChatGPTLauncherSetup.exe', 'ChatGPTProxyLauncher.exe')
    foreach ($name in $binaryNames) {
        $built = Join-Path $projectRoot ('outputs\' + $name)
        $binaryVersion = [Diagnostics.FileVersionInfo]::GetVersionInfo($built).FileVersion
        if ($binaryVersion -cne $releaseVersion) { throw ('Release binary version mismatch: ' + $name) }
        $staged = Join-Path $stage $name
        [IO.File]::Copy($built, $staged, $false)
        if ((Get-Sha256 $built) -ne (Get-Sha256 $staged)) { throw 'Staged binary mismatch.' }
    }
    Write-SourceZip (Join-Path $stage 'ChatGPTLauncher-source.zip') $sources
    foreach ($name in $sourceNames) {
        if ((Get-Sha256 (Join-Path $projectRoot $name)) -ne $sourceHashes[$name]) { throw 'Source changed while packaging.' }
    }

    $uploads = $binaryNames + 'ChatGPTLauncher-source.zip'
    # Evidence stays local. It is not a release asset.
    $evidence = $stage + '-evidence'
    [IO.Directory]::CreateDirectory($evidence) | Out-Null
    $attachment = 'chatroute.build.json'
    $mode = if ($hasRoute) { 'embedded' } else { 'absent' }
    & (Join-Path $projectRoot 'work\chatroute-build.exe') (Join-Path $stage $binaryNames[0]) "v$releaseVersion" $sourceCommit (Join-Path $evidence $attachment) $mode
    if ($LASTEXITCODE) { throw "Embedded ChatRoute verification failed ($LASTEXITCODE)." }
    if ($hasRoute -and !$TestPackage) {
        $current = Get-Content -LiteralPath (Join-Path $evidence $attachment) -Raw | ConvertFrom-Json
        foreach ($old in Get-ChildItem -Path 'Releases\v*\chatroute.build.json','Releases\.evidence\v*\chatroute.build.json' -File -ErrorAction SilentlyContinue) {
            $prior = Get-Content -LiteralPath $old.FullName -Raw | ConvertFrom-Json
            if ($prior.version -cne $current.version) { continue }
            foreach ($key in @('id','entry','entrySha256','manifestSha256','displaySha256','files')) {
                if (($prior.$key | ConvertTo-Json -Compress) -cne ($current.$key | ConvertTo-Json -Compress)) {
                    throw 'ChatRoute bytes changed. Increase the component version.'
                }
            }
        }
    }
    [IO.File]::WriteAllText((Join-Path $evidence 'launcher.update.json'), ($update | ConvertTo-Json -Compress), [Text.Encoding]::ASCII)
    $manifests = @('launcher.update.json')
    if ($hasRoute) { $manifests += $attachment }
    $checksums = foreach ($name in $uploads) { (Get-Sha256 (Join-Path $stage $name)) + '  ' + $name }
    [IO.File]::WriteAllLines((Join-Path $stage 'SHA256SUMS.txt'), [string[]]$checksums, [Text.Encoding]::ASCII)
    & (Join-Path $projectRoot 'tests\delivery-tests.ps1') -PackageDirectory $stage -SourceHashes $sourceHashes -EvidenceDirectory $evidence
    if ($TestPackage) {
        Write-Host ('Local test package: ' + $stage + '. Existing releases were not changed. Nothing was uploaded.')
        return
    }
    if ((Get-ReleaseCommit) -cne $sourceCommit) { throw 'Release commit changed.' }
    [IO.Directory]::CreateDirectory($archive) | Out-Null
    foreach ($name in $manifests) {
        [IO.File]::Copy((Join-Path $evidence $name), (Join-Path $archive $name))
    }
    [IO.Directory]::CreateDirectory($releaseDir) | Out-Null
    foreach ($name in ($uploads + @('SHA256SUMS.txt'))) {
        $source = Join-Path $stage $name
        $destination = Join-Path $releaseDir $name
        [IO.File]::Copy($source, $destination)
        if ((Get-Sha256 $source) -ne (Get-Sha256 $destination)) { throw ('Release copy mismatch: ' + $name) }
    }
    $notes = if ($releaseVersion.Contains('-')) { "Releases\v$releaseVersion.md" } else { 'Releases\README.md' }
    [IO.File]::Copy((Join-Path $projectRoot 'docs\release-upload.md'), (Join-Path $projectRoot $notes), $true)
    Write-Host ('Release files are ready in Releases\v' + $releaseVersion + '. Nothing was uploaded.')
} finally { Pop-Location }
