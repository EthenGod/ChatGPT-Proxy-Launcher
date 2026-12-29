# SPDX-License-Identifier: GPL-3.0-only
# The build only checks. Maintainers can explicitly sync version fields before committing.
[CmdletBinding()]
param([switch]$Sync, [string]$ProjectRoot)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if (!$ProjectRoot) { $ProjectRoot = Split-Path $PSScriptRoot }
. (Join-Path $PSScriptRoot 'release-level.ps1')
$file = Get-Item -LiteralPath (Join-Path $ProjectRoot 'tools/release-level.json')
if ($file.Length -gt 2048) { throw 'Release policy exceeds the update checker limit.' }
$policy = [IO.File]::ReadAllText($file.FullName) | ConvertFrom-Json
$null = New-LauncherUpdate $policy.tag ('0' * 40) $policy $null
$label = $policy.tag.Substring(1)
$number = $label.Split('-')[0]
$fixed = (Get-LauncherReleaseNumber $policy.tag).ToString()
$changes = [ordered]@{}
function Set-VersionField([string]$Name, [regex]$Pattern, [string]$Value, [int]$Count = 1) {
    $text = if ($changes.Contains($Name)) { $changes[$Name] } else {
        [IO.File]::ReadAllText((Join-Path $ProjectRoot $Name))
    }
    if ($Pattern.Matches($text).Count -ne $Count) { throw "Unexpected version fields in $Name" }
    $updated = $Pattern.Replace($text, '${1}' + $Value)
    if ($text -cne $updated) { $changes[$Name] = $updated }
}

# Edit only the version fields. These files are UTF-8 without BOM.
$v = '[0-9]+(?:\.[0-9]+){2,3}(?:-[0-9A-Za-z.-]+)?'
Set-VersionField 'src/AppVersion.h' '(?m)^(#define APP_VERSION_NUMBER )\d+(?:,\d+){3}(?=\r?$)' $fixed.Replace('.',',')
Set-VersionField 'src/AppVersion.h' ('(?m)^(#define APP_VERSION_TEXT ")' + $v + '(?=")') $number
Set-VersionField 'src/AppVersion.h' ('(?m)^(#define APP_RELEASE_VERSION ")' + $v + '(?=")') $label
foreach ($app in 'Setup','Launcher','Notice') {
    Set-VersionField "src/$app.manifest" '(<assemblyIdentity version=")\d+(?:\.\d+){3}(?=")' $fixed
}
foreach ($name in 'frontend/package.json','frontend/src-tauri/tauri.conf.json') {
    Set-VersionField $name ('(?m)^(  "version": ")' + $v + '(?=")') $label
}
Set-VersionField 'frontend/package-lock.json' ('("name": "chatgpt-launcher-setup-ui",\r?\n +"version": ")' + $v + '(?=")') $label 2
foreach ($name in 'frontend/src-tauri/Cargo.toml','frontend/Cargo.lock') {
    Set-VersionField $name ('(?m)^(name = "chatgpt-launcher-setup-ui"\r?\nversion = ")' + $v + '(?=")') $label
}
$repo = 'https://github\.com/EthenGod/ChatGPT-Proxy-Launcher/'
foreach ($suffix in '','.en','.ja') {
    $name = "docs/release-upload$suffix.md"
    Set-VersionField $name ('(' + $repo + 'blob/)v' + $v + '(?=/README)') $policy.tag 2
    Set-VersionField $name ('(' + $repo + 'releases/download/)v' + $v + '(?=/ChatGPTLauncherSetup\.exe)') $policy.tag 2
    Set-VersionField $name ('(\[[^\]\r\n]*?)v' + $v + '(?=[^\]\r\n]*\]\(' + $repo + 'releases/download/)') $policy.tag
}

if ($changes.Count -and !$Sync) { throw "Version differs from $($policy.tag) in $($changes.Keys -join ', '). Run tools/release-version.ps1 -Sync." }
foreach ($name in $changes.Keys) {
    [IO.File]::WriteAllText((Join-Path $ProjectRoot $name), $changes[$name], [Text.UTF8Encoding]::new($false))
}
$policy
