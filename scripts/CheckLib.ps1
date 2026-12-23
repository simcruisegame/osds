<#
  What scripts\check.ps1 and scripts\release.ps1 share: keeping earlier logs, the time of each test, and the proof
  that a full test run passed on this code. Dot-source this file. Needs no Unreal (scripts\Test-BuildHelpers.ps1).
#>

function Save-EarlierLog([string]$Log, [int]$Keep = 20) {
    # Moves a log to the folder Earlier beside it, named after the time it was last written, and returns the new
    # path ('' when there was none). A run that was stopped lost its result when the next one wrote over it
    # (2026-12-22). Only the newest $Keep logs of that name stay. Throws when another run still writes the log.
    if (-not (Test-Path -LiteralPath $Log)) { return '' }
    $Old = Get-Item -LiteralPath $Log
    $Dir = Join-Path $Old.DirectoryName 'Earlier'
    New-Item -ItemType Directory -Force $Dir | Out-Null
    $Name = "$($Old.BaseName)-$($Old.LastWriteTime.ToString('yyyyMMdd-HHmmss'))"
    $To = Join-Path $Dir "$Name$($Old.Extension)"
    for ($I = 2; Test-Path -LiteralPath $To; $I++) { $To = Join-Path $Dir "$Name-$I$($Old.Extension)" }
    try { [IO.File]::Move($Old.FullName, $To) }
    catch { throw "The log $Log cannot be moved to ${Dir}: another run may still write it ($($_.Exception.GetBaseException().Message))" }
    $Mine = '^' + [regex]::Escape($Old.BaseName) + '-\d{8}-\d{6}(-\d+)?' + [regex]::Escape($Old.Extension) + '$'
    Get-ChildItem -LiteralPath $Dir -File | Where-Object { $_.Name -match $Mine } | Sort-Object LastWriteTimeUtc, Name -Descending |
        Select-Object -Skip $Keep | Remove-Item -Force -ErrorAction SilentlyContinue
    return $To
}

function Get-SlowTests([string[]]$Lines, [double]$OverSeconds = 20) {
    # The finished tests that took longer than this, slowest first, from the times at the start of the log's lines.
    $Began = @{}
    $Slow = foreach ($Line in $Lines) {
        if ($Line -notmatch '^\[(\d{4}\.\d\d\.\d\d-\d\d\.\d\d\.\d\d:\d{3})\].*Test (Started|Completed)\. .*Path=\{([^}]*)\}') { continue }
        $At = [datetime]::ParseExact($Matches[1], 'yyyy.MM.dd-HH.mm.ss:fff', [Globalization.CultureInfo]::InvariantCulture)
        $Path = $Matches[3]
        if ($Matches[2] -eq 'Started') { $Began[$Path] = $At }
        elseif ($Began.ContainsKey($Path)) {
            $Took = ($At - $Began[$Path]).TotalSeconds
            $Began.Remove($Path)
            if ($Took -gt $OverSeconds) { [pscustomobject]@{ Path = $Path; Seconds = $Took } }
        }
    }
    return @($Slow | Sort-Object Seconds -Descending)
}

# Files that change nothing in the game or its tests.
function Test-NotePath([string]$Path) { return $Path -match '(?i)\.md$|^docs/' }

function Get-GitLines([string]$Root, [string[]]$GitArgs) {
    # The lines git prints; throws when git fails, so that no answer never looks like "nothing changed".
    $Out = @(& git -C $Root -c core.quotepath=off -c core.safecrlf=false @GitArgs)
    if ($LASTEXITCODE -ne 0) { throw "git $($GitArgs[0]) failed ($LASTEXITCODE)" }
    return $Out
}

function Get-CodeState([string]$Root) {
    # The commit and every changed or new file that is not a note.
    try {
        $Commit = "$(Get-GitLines $Root @('rev-parse', 'HEAD'))"
        $Changed = @(Get-GitLines $Root @('status', '--porcelain', '--no-renames', '--untracked-files=all') | Where-Object { $_ } |
            ForEach-Object { $_.Substring(3).Trim('"') } | Where-Object { -not (Test-NotePath $_) })
        return [pscustomobject]@{ Commit = $Commit; Changed = $Changed; Error = '' }
    }
    catch { return [pscustomobject]@{ Commit = ''; Changed = @(); Error = $_.Exception.Message } }
}

function Get-ShortList([string[]]$Names) {
    return "$(@($Names | Select-Object -First 3) -join ', ')$(if ($Names.Count -gt 3) { " and $($Names.Count - 3) more" })"
}

function Get-NoProofReasons($Before, $After, $Stale = $null) {
    # Why a full run that passed proves nothing about a commit. $Stale: Get-StaleBinary of a run with -NoBuild.
    if ($Before.Error -or $After.Error) { return "git gave no answer ($($Before.Error)$($After.Error))" }
    if ($Before.Commit -ne $After.Commit) { "the commit changed during the run ($($Before.Commit) to $($After.Commit))" }
    $Changed = @(@($Before.Changed) + @($After.Changed) | Where-Object { $_ } | Select-Object -Unique)
    if ($Changed.Count) { "files are not committed: $(Get-ShortList $Changed)" }
    if ($Stale -and $Stale.Stale) { "it ran on an old build: $($Stale.Reason)" }
}

function Write-FullPass([string]$Root, [string]$Commit) {
    $File = Join-Path $Root 'Saved\Checks\full-pass.txt'
    New-Item -ItemType Directory -Force (Split-Path $File) | Out-Null
    Set-Content -LiteralPath $File -Value "$Commit $(Get-Date -Format s)" -Encoding ascii
}

function Get-FullPassProblem([string]$Root, [switch]$CommitsOnly) {
    # '' when a full run passed on this code, else why not. The two commits may differ in notes only.
    $File = Join-Path $Root 'Saved\Checks\full-pass.txt'
    if (-not (Test-Path -LiteralPath $File)) { return "no full test run has passed in this checkout (no $File)" }
    if ("$(Get-Content -LiteralPath $File -TotalCount 1)" -notmatch '^([0-9a-f]{40})( |$)') { return "$File names no commit" }
    $Tested = $Matches[1]
    try { $Since = @(Get-GitLines $Root @('diff', '--name-only', '--no-renames', $Tested, 'HEAD') | Where-Object { $_ -and -not (Test-NotePath $_) }) }
    catch { return "the tested commit $Tested cannot be compared with this one ($($_.Exception.Message))" }
    if ($Since.Count) { return "the code changed since the full test run of $($Tested): $(Get-ShortList $Since)" }
    if ($CommitsOnly) { return '' }
    $Now = Get-CodeState $Root
    if ($Now.Error) { return $Now.Error }
    if ($Now.Changed.Count) { return "files are not committed: $(Get-ShortList $Now.Changed) (a package run saves the materials again: put those back with git checkout)" }
    return ''
}
