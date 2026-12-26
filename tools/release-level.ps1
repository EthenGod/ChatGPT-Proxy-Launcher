# SPDX-License-Identifier: GPL-3.0-only
# ASCII for Windows PowerShell. The release owner reviews this small file with the version bump.
function New-LauncherUpdate([string]$Tag, [string]$Commit, [object]$Policy, [object]$Previous) {
    if ($Tag -cnotmatch '\Av[0-9]+(?:\.[0-9]+){2,3}(?:-[0-9A-Za-z]+(?:[.-][0-9A-Za-z]+)*)?\z' -or
        $Commit -cnotmatch '\A[a-f0-9]{40}\z' -or $Policy.tag -cne $Tag) { throw 'Update policy does not match release.' }
    $preview = $Tag.Contains('-')
    if (($preview -and $Policy.level -cne 'preview') -or (!$preview -and $Policy.level -cnotin @('normal','important'))) {
        throw 'Invalid release level.'
    }
    $fix = $Policy.latestImportant
    if ($fix -isnot [string] -or ($fix -and $fix -cnotmatch '\Av[0-9]+(?:\.[0-9]+){2,3}\z') -or
        (($Policy.level -ceq 'important') -ne ($fix -ceq $Tag))) { throw 'Invalid latest important release.' }
    $number = [version]$Tag.Substring(1).Split('-')[0]
    if ($fix) {
        $last = [version]$fix.Substring(1)
        if ($last -gt $number -or ($preview -and $last -eq $number)) { throw 'Important release is newer than this build.' }
    }
    if (!$preview -and $Previous -and $Previous.latestImportant) {
        $baseline = [version]$Previous.latestImportant.Substring(1)
        if (!$fix -or $last -lt $baseline -or ($Policy.level -ceq 'normal' -and $fix -cne $Previous.latestImportant)) {
            throw 'Missing or unrecognized important release.'
        }
    }
    [ordered]@{schemaVersion=1; tag=$Tag; sourceCommit=$Commit; level=$Policy.level; latestImportant=$fix}
}
