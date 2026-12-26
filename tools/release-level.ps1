# SPDX-License-Identifier: GPL-3.0-only
# ASCII for Windows PowerShell. The release owner reviews this small file with the version bump.
# ReleaseVersion.h treats a missing fourth component as zero, unlike System.Version.
function Get-LauncherReleaseNumber([string]$Tag) {
    if ($Tag.Length -gt 128) { throw 'Version too long.' }
    $v = [version]$Tag.Substring(1).Split('-')[0]
    if ($v.Major -gt 65535 -or $v.Minor -gt 65535 -or $v.Build -gt 65535 -or $v.Revision -gt 65535) {
        throw 'Version component out of range.'
    }
    return [version]::new($v.Major, $v.Minor, $v.Build, [Math]::Max(0, $v.Revision))
}
# v1.5.0 needs both sidecars. Never carry this exception forward by changing the release tag.
function Test-LauncherLegacyAttachments([string]$Tag, [bool]$Embedded, [bool]$TestOnly) {
    if ($Tag -cne 'v1.5.1') { return $false }
    if (!$Embedded -and !$TestOnly) { throw 'v1.5.1 requires the reviewed ChatRoute package.' }
    return $Embedded
}
function New-LauncherUpdate([string]$Tag, [string]$Commit, [object]$Policy, [object]$Previous) {
    if ($Tag -cnotmatch '\Av[0-9]+(?:\.[0-9]+){2,3}(?:-[0-9A-Za-z]+(?:[.-][0-9A-Za-z]+)*)?\z' -or
        $Commit -cnotmatch '\A[a-f0-9]{40}\z' -or $Policy.tag -cne $Tag) { throw 'Update policy does not match release.' }
    $names = if ($Policy -is [Collections.IDictionary]) { $Policy.Keys } else { $Policy.PSObject.Properties.Name }
    if (@($names).Count -ne 3 -or (Compare-Object @('tag','level','latestImportant') @($names) -CaseSensitive) -or
        $Policy.tag -isnot [string] -or $Policy.level -isnot [string]) { throw 'Invalid policy fields.' }
    $preview = $Tag.Contains('-')
    if (($preview -and $Policy.level -cne 'preview') -or (!$preview -and $Policy.level -cnotin @('normal','important'))) {
        throw 'Invalid release level.'
    }
    $fix = $Policy.latestImportant
    if ($fix -isnot [string] -or ($fix -and $fix -cnotmatch '\Av[0-9]+(?:\.[0-9]+){2,3}\z') -or
        (($Policy.level -ceq 'important') -ne ($fix -ceq $Tag))) { throw 'Invalid latest important release.' }
    $number = Get-LauncherReleaseNumber $Tag
    if ($fix) {
        $last = Get-LauncherReleaseNumber $fix
        if ($last -gt $number -or ($last -eq $number -and $fix -cne $Tag)) { throw 'Inconsistent important release number.' }
    }
    if (!$preview -and $Previous -and $Previous.latestImportant) {
        $baseline = Get-LauncherReleaseNumber $Previous.latestImportant
        if (!$fix -or $last -lt $baseline -or ($Policy.level -ceq 'normal' -and $fix -cne $Previous.latestImportant)) {
            throw 'Missing or unrecognized important release.'
        }
    }
    [ordered]@{schemaVersion=1; tag=$Tag; sourceCommit=$Commit; level=$Policy.level; latestImportant=$fix}
}
