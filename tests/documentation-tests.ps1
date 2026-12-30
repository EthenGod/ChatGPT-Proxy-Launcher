# SPDX-License-Identifier: GPL-3.0-only
param([string]$ProjectRoot = '')
$ErrorActionPreference = 'Stop'
if (!$ProjectRoot) { $ProjectRoot = Split-Path $PSScriptRoot }
$ProjectRoot = [IO.Path]::GetFullPath($ProjectRoot)
$suffixes = @('', '.en', '.ja')
$localeTags = @('zh-CN', 'en-US', 'ja-JP')
$groups = @('README', 'docs/translating', 'docs/taskbar-repair', 'docs/proxy-coverage', 'docs/release-upload', 'assets/README')
$releaseTag = 'v' + (ConvertFrom-Json ([IO.File]::ReadAllText((Join-Path $ProjectRoot 'frontend/package.json')))).version
$sources = @(& (Join-Path $ProjectRoot 'tools/release-sources.ps1') -ProjectRoot $ProjectRoot)
$rootPrefix = $ProjectRoot.TrimEnd('\') + '\'

function Resolve-PackagedLink([string]$Document, [string]$Target, [switch]$AllowDirectory) {
    $page = Join-Path $ProjectRoot $Document
    $relative = [Uri]::UnescapeDataString(($Target -split '#', 2)[0])
    $resolved = if ($relative) { [IO.Path]::GetFullPath((Join-Path (Split-Path $page) $relative)) } else { $page }
    if ($resolved.StartsWith($rootPrefix, [StringComparison]::OrdinalIgnoreCase)) {
        $entry = $resolved.Substring($rootPrefix.Length).Replace('\', '/')
        # The release manifest has already checked that each named file exists.
        if ($sources -ccontains $entry) { return $resolved }
        if ($AllowDirectory -and [IO.Directory]::Exists($resolved)) {
            $directory = $entry.TrimEnd('/') + '/'
            foreach ($file in $sources) {
                if ($file.StartsWith($directory, [StringComparison]::Ordinal)) { return $resolved }
            }
        }
    }
    throw "Link target missing from source package in ${Document}: $Target"
}

$userDocs = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
$count = 0
foreach ($group in $groups) {
    $baseName = ($group -split '/')[-1]
    $baseCode = $null
    foreach ($suffix in $suffixes) {
        $name = $group + $suffix + '.md'
        [void]$userDocs.Add($name)
        $path = Join-Path $ProjectRoot $name
        $text = [IO.File]::ReadAllText($path)
        if ($sources -cnotcontains $name) { throw "Document missing from release sources: $name" }
        $firstLine = ($text -split '\r?\n', 2)[0]
        $navigation = @([regex]::Matches($firstLine, '\]\(([^)\r\n]+)\)'))
        if ($navigation.Count -ne $suffixes.Count) { throw "Missing language links: $name" }
        for ($i = 0; $i -lt $suffixes.Count; ++$i) {
            $expected = $baseName + $suffixes[$i] + '.md'
            if ($navigation[$i].Groups[1].Value -cne $expected) { throw "Incorrect language navigation: $name" }
        }
        foreach ($match in [regex]::Matches($text, '\]\(([^)\r\n]+)\)')) {
            $target = $match.Groups[1].Value
            if ($target -match '^(https?://|#|mailto:)') { continue }
            $null = Resolve-PackagedLink $name $target
        }
        # Commands must remain identical across translations, including quotes and arguments.
        $blocks = @([regex]::Matches($text, '(?ms)^[ \t]*```[^\r\n]*\r?\n(.*?)^[ \t]*```'))
        $code = @($blocks | ForEach-Object { ($_.Groups[1].Value -split '\r?\n' | ForEach-Object { $_.Trim() }) -join "`n" }) -join "`n---`n"
        if ($suffix -eq '') { $baseCode = $code }
        elseif ($code -cne $baseCode) { throw "Translated command example differs: $name" }
        if ($group -eq 'docs/translating') {
            $keys = @([regex]::Matches($text, '`([a-z]+)\.\*`') | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
            if ($keys -cnotcontains 'notice') { throw "Missing notification key prefix: $name" }
            if ($suffix -eq '') { $baseKeys = $keys -join ',' }
            elseif (($keys -join ',') -cne $baseKeys) { throw "Translated key prefixes differ: $name" }
        }
        if ($group -eq 'docs/proxy-coverage') {
            # Keep the three comparison columns, program names, endpoints and tested versions in sync.
            $rows = [regex]::Matches($text, '(?m)^\|(?:[^|\r\n]+\|){4}\r?$').Count
            $terms = @([regex]::Matches($text, '`[^`\r\n]+`|\b\d+(?:\.\d+){2,3}\b') |
                ForEach-Object Value | Sort-Object)
            if ($rows -lt 3 -or $terms.Count -eq 0) { throw "Missing proxy comparison: $name" }
            if ($suffix -eq '') { $baseRows = $rows; $baseTerms = $terms -join ',' }
            elseif ($rows -ne $baseRows -or ($terms -join ',') -cne $baseTerms) {
                throw "Translated proxy coverage differs: $name"
            }
        }
        if ($group -eq 'README') {
            $tag = $localeTags[[Array]::IndexOf($suffixes, $suffix)]
            $catalog = ConvertFrom-Json ([IO.File]::ReadAllText((Join-Path $ProjectRoot ('locales/' + $tag + '.json'))))
            foreach ($key in @('setup.language.system', 'ui.startup', 'ui.desktop',
                'ui.proxy', 'setup.option.codex', 'setup.option.cloudcodex', 'setup.section.preview', 'setup.section.advanced',
                'setup.label.fallback', 'setup.fallback.appid', 'setup.fallback.direct', 'setup.fallback.stop',
                'ui.programs.unadapted', 'ui.programs.adapted', 'ui.programs.verified', 'ui.programs.verification', 'ui.programs.source', 'ui.programs.release',
                'setup.action.add', 'setup.action.openstartup', 'setup.action.deploy', 'setup.action.save')) {
                if (!$text.Contains($catalog.strings.$key)) { throw "README no longer matches UI caption ${key}: $name" }
            }
        }
        if ($group -eq 'docs/release-upload') {
            # GitHub already displays the release title above the body.
            if ($text -match '(?m)^[ \t]*(?:#(?:[ \t]|\r?$)|=+[ \t]*\r?$|<h1\b)') {
                throw "Remove the duplicate top-level heading from the release notes: $name"
            }
            $downloads = [regex]::Matches($text, 'https://github\.com/[^)\s]+/releases/download/[^)\s]+')
            $expectedDownload = "https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/$releaseTag/ChatGPTLauncherSetup.exe"
            if ($downloads.Count -ne 1 -or $downloads[0].Value -cne $expectedDownload) { throw "Incorrect release download: $name" }
            $command = 'irm https://raw.githubusercontent.com/EthenGod/ChatGPT-Proxy-Launcher/master/setup.ps1 | iex'
            if (!$blocks.Count -or $blocks[0].Groups[1].Value.Trim() -cne $command) {
                throw "Missing or changed PowerShell quick start: $name"
            }
        }
        ++$count
    }
}
Write-Host "PASS documentation: $count documents, language navigation, local links, UI captions, identical commands/downloads and source-package inclusion"

# The archive has no .git directory. Derive the map and developer pages from
# the same source list used for packaging, excluding localized user guides.
$developerDocs = @('AGENTS.md', 'HANDOFF.md', 'docs/developer-guide.md')
$developerDocs += @($sources | Where-Object {
    $_ -cmatch '^docs/[^/]+\.md$' -and $_ -cne 'docs/developer-guide.md' -and !$userDocs.Contains($_)
})
$folders = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
foreach ($file in $sources) {
    for ($i = $file.IndexOf('/'); $i -ge 0; $i = $file.IndexOf('/', $i + 1)) {
        [void]$folders.Add($file.Substring(0, $i + 1))
    }
}
$guide = [IO.File]::ReadAllText((Join-Path $ProjectRoot 'docs/developer-guide.md'))
foreach ($folder in $folders) {
    if (!$guide.Contains("[$folder](../$folder)")) { throw "Missing project map entry: $folder" }
}
Write-Host "PASS project map: $($folders.Count) source directories"
$reportForm = '.github/ISSUE_TEMPLATE/bug.yml'
$reportUrl = 'https://github.com/EthenGod/ChatGPT-Proxy-Launcher/issues/new?template=bug.yml'
foreach ($file in @('src/ProjectLinks.h','frontend/src/features/setup/FeedbackDialog.tsx')) {
    $content = [IO.File]::ReadAllText((Join-Path $ProjectRoot $file))
    if (!$content.Contains($reportUrl)) { throw "Feedback form URL mismatch in $file" }
}
$form = [IO.File]::ReadAllText((Join-Path $ProjectRoot $reportForm))
if ($sources -cnotcontains $reportForm -or !$form.Contains('id: diagnostics') -or !$form.Contains('Diagnostics')) {
    throw 'Missing diagnostics field or source package entry for feedback form'
}
$powerShellBlocks = 0; $jsonBlocks = 0
foreach ($name in $developerDocs) {
    $path = Join-Path $ProjectRoot $name
    $text = [IO.File]::ReadAllText($path)
    if ($sources -cnotcontains $name) { throw "Developer document missing from source package: $name" }
    foreach ($link in [regex]::Matches($text, '\]\(([^)\r\n]+)\)')) {
        $target = $link.Groups[1].Value
        if ($target -match '^(https?://|mailto:)') { continue }
        $parts = $target -split '#', 2
        $resolved = Resolve-PackagedLink $name $target -AllowDirectory
        if ($parts.Count -eq 2) {
            $headings = [regex]::Matches([IO.File]::ReadAllText($resolved), '(?m)^#{1,6}\s+(.+?)\r?$')
            $anchors = @($headings | ForEach-Object {
                $heading = $_.Groups[1].Value.Trim().ToLowerInvariant() -replace '[^\p{L}\p{N}\p{M}_ -]', ''
                $heading -replace ' ', '-'
            })
            if ($anchors -cnotcontains [Uri]::UnescapeDataString($parts[1])) { throw "Broken developer anchor in ${name}: $target" }
        }
    }
    foreach ($block in [regex]::Matches($text, '(?ms)^```(powershell|json)\r?\n(.*?)^```')) {
        $language = $block.Groups[1].Value; $source = $block.Groups[2].Value
        if ($language -eq 'powershell') {
            $tokens = $null; $errors = $null
            $null = [Management.Automation.Language.Parser]::ParseInput($source, [ref]$tokens, [ref]$errors)
            if ($errors.Count) { throw "Invalid PowerShell example in ${name}: $($errors[0].Message)" }
            ++$powerShellBlocks
        } else {
            $null = ConvertFrom-Json -InputObject $source -ErrorAction Stop
            ++$jsonBlocks
        }
    }
}
foreach ($example in @('docs/examples/chatroute-stun.json', 'docs/examples/deploy-minimal-v1.json', 'docs/examples/companion-v1.json', 'docs/examples/companion-task-v1.json', 'docs/examples/companion-context.ps1')) {
    if ($sources -cnotcontains $example) { throw "Integration example missing from source package: $example" }
}
$stun = Get-Content -LiteralPath (Join-Path $ProjectRoot 'docs/examples/chatroute-stun.json') -Raw -Encoding UTF8 | ConvertFrom-Json
$targets = @{ 'stun.cloudflare.com:3478' = 13478; 'turn.cloudflare.com:443' = 13443 }
if (@($stun.listeners).Count -ne $targets.Count -or !$stun.dns.enable -or
    @($stun.dns.'nameserver-policy'.PSObject.Properties).Count -ne $targets.Count) { throw 'Invalid STUN example scope' }
foreach ($target in $targets.Keys) {
    $match = @($stun.listeners | Where-Object target -eq $target)
    if ($match.Count -ne 1 -or $match[0].listen -ne '127.0.0.1' -or $match[0].port -ne $targets[$target] -or
        $match[0].type -ne 'tunnel' -or
        ($match[0].network -join ',') -ne 'udp' -or $match[0].proxy -ne 'RTC-UDP' -or
        ($stun.dns.'nameserver-policy'.($target.Split(':')[0]) -join ',') -ne 'https://dns.google/dns-query#RTC-UDP') {
        throw 'Invalid STUN target, listener or DNS scope'
    }
}
Write-Host "PASS developer docs: $($developerDocs.Count) documents, local links/anchors, $powerShellBlocks PowerShell examples, $jsonBlocks JSON examples and package inclusion"
