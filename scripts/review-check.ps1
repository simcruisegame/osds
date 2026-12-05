<#
.SYNOPSIS
  Checks that every launch under a folder has been reviewed: each review.md has a verdict (PASS,
  FAIL or N/A) for every item and the reviewer's name.

.DESCRIPTION
  Prints, for each review.md under -Path, the items still TODO and the items that FAIL. Exits 0
  only when every sheet is complete and none has a FAIL. For a pre-flight folder (one with
  report.md and a pre-flight that passed its own checks) a complete review with no FAIL adds the
  PASS row to %LOCALAPPDATA%\OSDS\preflight-index.csv that scripts\playtest.ps1 needs;
  a FAIL adds a FAIL row.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\review-check.ps1 Saved\Review\20261114-0130-abc1234
#>
param([Parameter(Mandatory = $true)][string]$Path)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'ReviewLib.ps1')
$Path = (Resolve-Path $Path).Path
$Sheets = @(Get-ChildItem $Path -Recurse -Filter 'review.md')
if (-not $Sheets.Count) { Write-Host "No review.md under $Path"; exit 1 }
$Report = Join-Path $Path 'report.md'
$Marker = Join-Path $Path 'preflight-auto.txt'
$IsPreflight = (Test-Path $Report) -and (Test-Path $Marker)
$Auto = @(if ($IsPreflight) { Get-Content -LiteralPath $Marker })
$Paired = $Auto -contains 'timing paired'
$Incomplete = 0; $Failed = 0; $Invalid = 0
if ($Paired) {
    $ExpectedCases = @($Auto | Where-Object { $_ -like 'case *' } | ForEach-Object { $_.Substring(5) })
    $ActualCases = @($Sheets | Where-Object { $_.Directory.Parent.FullName -eq $Path } | ForEach-Object { $_.Directory.Name })
    if (!$ExpectedCases.Count -or $ActualCases.Count -ne $Sheets.Count -or $ActualCases.Count -ne $ExpectedCases.Count -or
        (Compare-Object $ExpectedCases $ActualCases)) {
        $Invalid++
        Write-Host "NOT VALID FOR SIGN-OFF expected cases [$($ExpectedCases -join ', ')], found [$($ActualCases -join ', ')]"
    }
}
foreach ($S in $Sheets) {
    $T = Test-ReviewSheet $S.FullName
    $Rel = $S.FullName.Substring($Path.Length).TrimStart('\')
    if (-not $T.Complete) { $Incomplete++; Write-Host "NOT REVIEWED $Rel : $($T.Todo -join '; ')" }
    elseif ($T.Failed.Count) { $Failed++; Write-Host "REVIEWED, FAIL $Rel : $($T.Failed -join '; ')" }
    else { Write-Host "REVIEWED, PASS $Rel" }
    # The graphics the game really had (the REVIEW SETTINGS line): below the top preset, the screen's
    # resolution or the preset's screen percentage, the run is not valid for sign-off.
    $Log = Join-Path $S.DirectoryName 'game.log'
    $Set = if (Test-Path $Log) { Select-String -Path $Log -Pattern 'REVIEW SETTINGS .*valid=(\w+) why=(\S+)' | Select-Object -Last 1 } else { $null }
    $InvalidReasons = @()
    if (-not $Set -or $Set.Matches[0].Groups[1].Value -ne 'yes') {
        $InvalidReasons += $(if ($Set) { $Set.Matches[0].Groups[2].Value } else { 'no REVIEW SETTINGS line in game.log' })
    }
    if ($IsPreflight) {
        $StatsPath = Join-Path $S.DirectoryName 'preflight.json'
        $Stats = Read-ReviewJson $StatsPath
        if ($Paired) {
            $TimingDir = Join-Path $S.DirectoryName 'timing'
            if ($Stats -and "$($Stats.road)-$($Stats.car)" -ne $S.Directory.Name) { $InvalidReasons += 'visual-drive-mismatch' }
            $Pair = @{
                Visual = $Stats; Timing = (Read-ReviewJson (Join-Path $TimingDir 'preflight.json'))
                VisualSettings = (Read-ReviewJson (Join-Path $S.DirectoryName 'review.json')).settings
                TimingSettings = Read-ReviewJson (Join-Path $TimingDir 'settings.json')
                Road = $Stats.road; Car = $Stats.car
            }
            $InvalidReasons += @(Get-PairedPreflightReasons @Pair)
        } elseif ($Stats) {
            $InvalidReasons += @(Get-ReviewFrameTimingReasons $Stats)
        } else { $InvalidReasons += 'no pre-flight receipt' }
    }
    if ($InvalidReasons.Count) {
        $Invalid++
        Write-Host "NOT VALID FOR SIGN-OFF $Rel : $($InvalidReasons -join ', ')"
    }
}

# A pre-flight run: record the reviewed result for scripts\playtest.ps1.
if ($IsPreflight -and $Incomplete -eq 0) {
    $Commit = ($Auto | Where-Object { $_ -like 'commit *' }) -replace '^commit ', ''
    $AutoResult = ($Auto | Where-Object { $_ -like 'result *' }) -replace '^result ', ''
    $Verdict = if ($AutoResult -eq 'PASS' -and $Failed -eq 0 -and $Invalid -eq 0) { 'PASS' } else { 'FAIL' }
    $Index = Join-Path $env:LOCALAPPDATA 'OSDS\preflight-index.csv'
    if (Test-Path $Index) {
        $Why = if ($Verdict -eq 'PASS') { 'reviewed' } else { "reviewed: automatic $AutoResult, $Failed sheets with FAIL items, $Invalid not valid for sign-off" }
        "$(Get-Date -Format 'yyyyMMdd-HHmmss'),$Commit,$Verdict,$($Sheets.Count),,,$Report,`"$Why`"" | Add-Content -Encoding utf8 $Index
        Write-Host "Index: $Commit $Verdict ($Why)"
    }
}
Write-Host ("{0} sheets: {1} not reviewed, {2} with FAIL items, {3} NOT VALID FOR SIGN-OFF" -f $Sheets.Count, $Incomplete, $Failed, $Invalid)
if ($Incomplete -or $Failed -or $Invalid -or ($IsPreflight -and $AutoResult -ne 'PASS')) { exit 1 }
Write-Host 'ALL REVIEWED, NO FAIL'
exit 0
