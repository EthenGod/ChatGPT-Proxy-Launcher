# SPDX-License-Identifier: GPL-3.0-only
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot '..\tools\release-level.ps1')
$rejected=$false
try { New-LauncherUpdate v1.5.3 ('a'*40) @{tag='v1.5.3';level='normal';latestImportant='';extra=1} $null }
catch { $rejected=$true }
if (!$rejected) {throw 'Unexpected field accepted'}
if (!(Test-LauncherLegacyAttachments v1.5.1 $true $false)) {throw 'Missing compatibility files'}
if (Test-LauncherLegacyAttachments v1.5.1 $false $true) {throw 'Incomplete compatibility pair'}
$rejected=$false
try { Test-LauncherLegacyAttachments v1.5.1 $false $false } catch { $rejected=$true }
if (!$rejected) { throw 'Missing ChatRoute accepted' }
foreach ($tag in 'v1.5.1-beta.1','v1.5.1.0','v1.5.2','v1.6.0-beta.1','v2.0.0') {
    if (Test-LauncherLegacyAttachments $tag $true $false) {throw "Unexpected compatibility files in $tag"}
}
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
