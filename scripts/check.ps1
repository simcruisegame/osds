<#
.SYNOPSIS
  Builds OSDS and runs its automation tests; exits 1 if anything failed.

.DESCRIPTION
  The Unreal successor of the Godot client's scripts/check.sh and ScriptErrorGuard:
  one command that builds the editor target, runs the OSDS.* automation tests
  headless, and fails on any failed test, on a test that never reported, or on an
  error the game itself logged (an ensure, a fatal error, or an Error line from a
  OSDS log category), so a check cannot pass after an abandoned function.
  The benches' calibration bands live in the tests themselves.
  Before the build it also runs the script helper tests and the Material knowledge validator (Python 3).

.PARAMETER Filter
  Test path prefix (default OSDS; for example OSDS.Vehicle or OSDS.Audio).

.PARAMETER Slots
  How many headless test runs may run at once on this PC (1 to 3). Default: $env:OSDS_TEST_SLOTS,
  else what the free memory allows (free GB minus 8, divided by one test editor's peak;
  at least 2 when 20 GB or more is free).
  Test runs start without the MCP plugin and with -nullrhi, so they use neither port 8000
  nor the GPU and do not wait for the one-editor lock that play tests and MCP sessions hold.

.PARAMETER Tier
  full (the default; run it before a merge) runs every test that matches -Filter, then the
  view check (a game, off screen). fast skips the slow tests, the ones tagged [Slow] in
  Config\Tests\Tags.ini, and the view check: it starts no game. On the project PC the fast
  tests took 954 s on 2026-12-23; five tests of 242 s in that run moved to the slow tier after it, so
  about 12 min is expected (calculated, not measured). A fast run names every test over 20 s: SLOW IN FAST.
  A test that is not in that list runs in both tiers. Run fast after each change, full once
  per batch of changes before a merge.

.PARAMETER NoBuild
  Skip the build (the editor binaries must be current). Without it the build is still
  skipped when no file under Source\ and no .uproject changed since the last good build
  of this checkout (Saved\CheckBuild.stamp).

.PARAMETER ForceBuild
  Run Build.bat even when the sources did not change.

.PARAMETER EngineDir
  The Unreal Engine 5.8 directory (default: $env:UE_ROOT, else C:\Program Files\Epic Games\UE_5.8).

.PARAMETER TimeoutMinutes
  Stop the test run (the editor and its children) after this many minutes and fail. Default by
  tier: fast 20, full 60 (the full tier runs the fast tier's tests and the slow ones; with one
  20 min limit for both, every full run on the project PC timed out, for example 2026-12-06 7eb37158).

.PARAMETER LockTimeoutMinutes
  How long to wait for a free headless test slot on this PC (default 60).
  Builds queue on Unreal Build Tool's own mutex (-WaitMutex); the test run takes one of
  the headless slots in scripts\EditorLock.ps1, so checks from several worktrees share them.
  How many files a build compiles at once follows the free memory; $env:OSDS_MAX_JOBS sets the number, 0 leaves
  it to the build tool. A build stops at the first broken file; $env:OSDS_BUILD_STOP=0 shows every error.

.PARAMETER NoViewCheck
  Skip the view check (viewcheck.ps1 in this folder: the game at fixed places, the screenshots
  judged by AOsdsViewCheck). It runs after the automation tests pass and needs a GPU.

.PARAMETER LogName
  The test log's file name under Saved\Logs (default OsdsChecks.log). Two runs at once in one checkout
  (a build first, then -NoBuild with different -Filter values) each need their own.
  The log of the run before is kept in Saved\Logs\Earlier under its name and time (the newest 20 of each name).
  A run that is stopped at its time limit reports the tests that finished.

  A full run of every test (no -Filter, -CVars or -NoViewCheck) that passes with nothing uncommitted writes the
  commit to Saved\Checks\full-pass.txt; scripts\release.ps1 asks for it.

.PARAMETER CVars
  Console variables for the test editor, to run a bench with a switch at another value than it ships
  with: "osds.Steer.CatchTaper=0", or several with commas. Such a run writes no pass stamp.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\check.ps1
  powershell -ExecutionPolicy Bypass -File scripts\check.ps1 -Filter OSDS.Audio -NoBuild
#>
param(
    [string]$Filter = 'OSDS',
    [int]$Slots = 0,
    [ValidateSet('fast', 'full')][string]$Tier = 'full',
    [switch]$ForceBuild,
    [switch]$NoBuild,
    [string]$EngineDir = $(if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.8' }),
    [int]$TimeoutMinutes = 0,
    [int]$LockTimeoutMinutes = 60,
    [switch]$NoViewCheck,
    [ValidatePattern('^[\w-]+\.log$')][string]$LogName = 'OsdsChecks.log',
    [ValidatePattern('^([\w.]+=[-\w.]+(,[\w.]+=[-\w.]+)*)?$')][string]$CVars = ''
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
. (Join-Path $PSScriptRoot 'CheckLib.ps1')
$Root = Split-Path -Parent $PSScriptRoot
$Project = Join-Path $Root 'OSDS.uproject'
$Editor = Join-Path $EngineDir 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
$BuildBat = Join-Path $EngineDir 'Engine\Build\BatchFiles\Build.bat'
if (-not (Test-Path $Editor)) { Write-Host "No Unreal Editor at $Editor (set -EngineDir or UE_ROOT)."; exit 2 }

# Every run appends one line to Saved\CheckTimes.csv, so we can see where the time goes
# (waiting for the lock, building, testing) and how much memory one test editor needs.
$TimesCsv = Join-Path $Root 'Saved\CheckTimes.csv'
$Timing = @{ Tier = 'full'; Slots = ''; LockWait = 0; Build = 0; Test = 0; PeakGB = 0; Passed = 0; Failed = 0 }
function Write-CheckTime([string]$Result) {
    try {
        $Commit = (& git -C $Root rev-parse --short HEAD 2>$null)
        New-Item -ItemType Directory -Force (Split-Path $TimesCsv) | Out-Null
        if (-not (Test-Path $TimesCsv)) { 'date,commit,tier,filter,slots,lock_wait_s,build_s,test_s,peak_ram_gb,passed,failed,result' | Set-Content -Encoding utf8 $TimesCsv }
        $Line = '{0},{1},{2},{3},{4},{5},{6},{7},{8},{9},{10},{11}' -f (Get-Date -Format s), $Commit, $Timing.Tier, $Filter, $Timing.Slots,
            [int]$Timing.LockWait, [int]$Timing.Build, [int]$Timing.Test, $Timing.PeakGB, $Timing.Passed, $Timing.Failed, $Result
        Add-Content -Encoding utf8 $TimesCsv $Line
        Write-Host ("Times: lock wait {0} s, build {1} s, tests {2} s, editor peak {3} GB ({4})" -f [int]$Timing.LockWait, [int]$Timing.Build, [int]$Timing.Test, $Timing.PeakGB, $TimesCsv)
    }
    catch { Write-Host "Could not write $TimesCsv`: $_" }
}

$Timing.Tier = $Tier
# What is tested, for the proof that release.ps1 asks for: read before the build.
$Whole = $Tier -eq 'full' -and $Filter -eq 'OSDS' -and -not $CVars -and -not $NoViewCheck
if ($Whole) {
    $Before = Get-CodeState $Root
    # An older proof must not outlive a full run that fails.
    Remove-Item (Join-Path $Root 'Saved\Checks\full-pass.txt') -Force -ErrorAction SilentlyContinue
    # Said now, not after an hour of tests.
    $NoProof = @(Get-NoProofReasons $Before $Before)
    if ($NoProof.Count) { Write-Host "This full run will write no release proof: $($NoProof -join '; ')." }
}
if ($TimeoutMinutes -le 0) { $TimeoutMinutes = if ($Tier -eq 'full') { 60 } else { 20 } }

# While a GPU test (a game someone watches) holds its lock, the build and the test editor start at BelowNormal
# priority and Unreal Build Tool gets fewer parallel actions, so the watched game stays smooth (issue #69).
# With no GPU test running nothing changes. The check re-reads the lock before the build and before the tests.
$Self = [System.Diagnostics.Process]::GetCurrentProcess()
$SelfPriority = $Self.PriorityClass
function Set-CheckImpact($Impact) {
    try { $Self.PriorityClass = if ($Impact.Throttle) { $Impact.Priority } else { $SelfPriority } } catch { Write-Host "Could not set the priority: $_" }
}

# The self-tests of the script helpers (no Unreal needed).
foreach ($Script in 'Test-Helpers.ps1', 'Test-BuildHelpers.ps1') {
    & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot $Script) | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host 'SCRIPT HELPER TESTS FAILED'; Write-CheckTime 'helper-tests'; exit 1 }
}

# Material knowledge (data\knowledge\materials.json): the validator and its own tests, no network.
foreach ($Script in 'test_check_materials.py', 'check-materials.py') {
    & python (Join-Path $Root "lab\surface-graph\$Script") | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host 'MATERIAL KNOWLEDGE CHECK FAILED'; Write-CheckTime 'materials'; exit 1 }
}

# Asset licences (data/assets/licences.json): an asset without a licence entry, a folder without a credit,
# a local-only source that git tracks, or a CARLA skip-list asset in the catalogue stops the check. No network.
foreach ($Script in 'test_check_asset_licenses.py', 'check-asset-licenses.py') {
    & python -I (Join-Path $PSScriptRoot $Script) | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host 'ASSET LICENCE CHECK FAILED'; Write-CheckTime 'asset-licences'; exit 1 }
}

# Ground photograph sources (data/imagery/sources.json): every row sound, credited and linked. No network.
foreach ($Script in 'test_imagery_credits.py', 'imagery-credits.py') {
    [string[]]$Extra = if ($Script -eq 'imagery-credits.py') { '--check' } else { @() }
    & python -I (Join-Path $PSScriptRoot $Script) @Extra | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host 'GROUND PHOTOGRAPH CREDITS CHECK FAILED'; Write-CheckTime 'imagery-credits'; exit 1 }
}

# The asset map's street pieces (data/knowledge/assets/carla.json): upright ones throw a near shadow. No network.
& python -I (Join-Path $PSScriptRoot 'test_carla_asset_map.py') | Out-Host
if ($LASTEXITCODE -ne 0) { Write-Host 'ASSET MAP CHECK FAILED'; Write-CheckTime 'asset-map'; exit 1 }

# The race cars' models: no cage tube outside the car, no lining through the paint. No network.
& python -I (Join-Path $PSScriptRoot 'test_race_shells.py') | Out-Host
if ($LASTEXITCODE -ne 0) { Write-Host 'RACE CAR MODEL CHECK FAILED'; Write-CheckTime 'race-shells'; exit 1 }

# Every model the catalogue may place is a file, and the hand-kept rows (more.json) are whole. No network.
foreach ($Script in 'test_check_assets.py', 'check-assets.py') {
    & python -I (Join-Path $PSScriptRoot $Script) | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host 'ASSET FILES CHECK FAILED'; Write-CheckTime 'asset-files'; exit 1 }
}

# The trees' one shape, and the counter of trees that pop in a drive's video (skipped without numpy and OpenCV). No network.
& python (Join-Path $PSScriptRoot 'test_tree_pops.py') | Out-Host
if ($LASTEXITCODE -ne 0) { Write-Host 'TREE POPS CHECK FAILED'; Write-CheckTime 'tree-pops'; exit 1 }

# Transitions (data/knowledge/transitions.json, ADR 0008): sources, ranges, material ids, no zero-width Transition.
& python (Join-Path $Root 'lab\surface-graph\check-transitions.py') | Out-Host
if ($LASTEXITCODE -ne 0) { Write-Host 'TRANSITIONS CHECK FAILED'; Write-CheckTime 'transitions'; exit 1 }

# The Hive vocabulary and channel map (data/knowledge/vocab.json, channels.json; docs/hive.md): one id per surface
# across Material knowledge, the rule files and the C++ enums, and one writer per channel. No network.
foreach ($Script in 'test_check_vocab.py', 'check-vocab.py') {
    & python (Join-Path $Root "lab\surface-graph\$Script") | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host 'VOCABULARY CHECK FAILED'; Write-CheckTime 'vocabulary'; exit 1 }
}

# World Sense (data/knowledge/sense, ADR 0013): the book is sound, and the pack is what the book makes. No network.
& python (Join-Path $Root 'lab\sense\py\test_pack.py') | Out-Host
if ($LASTEXITCODE -ne 0) { Write-Host 'WORLD SENSE BOOK TESTS FAILED'; Write-CheckTime 'sense-book'; exit 1 }
& python (Join-Path $Root 'lab\sense\py\pack.py') --check | Out-Host
if ($LASTEXITCODE -ne 0) { Write-Host 'WORLD SENSE PACK CHECK FAILED'; Write-CheckTime 'sense-pack'; exit 1 }
# Its lots, laws, shares and nets, without Unreal (about 25 s); skipped where the C++ tools are not in their usual place.
if (Test-Path 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat') {
    $SenseOut = Join-Path $Root 'Intermediate\Sense'
    & cmd /c (Join-Path $Root 'lab\sense\cpp\build.bat') $SenseOut | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host 'WORLD SENSE CORE BUILD FAILED'; Write-CheckTime 'sense-core'; exit 1 }
    & (Join-Path $SenseOut 'sense_test.exe') $Root | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host 'WORLD SENSE CORE TEST FAILED'; Write-CheckTime 'sense-core'; exit 1 }
} else { Write-Host 'World Sense core test left out: no C++ build tools found' }

# Race tracks (data/tracks): lengths, start lines on the right piece of track, surface keys, cards. Needs uv and a cached
# shapely; no network. Without them it says so and goes on.
if ((Get-Command uv -ErrorAction SilentlyContinue) -and $(& uv run --quiet --no-project --offline --with shapely python -c 'import shapely'; $LASTEXITCODE -eq 0)) {
    & uv run --quiet --no-project --offline --with shapely python -W ignore (Join-Path $PSScriptRoot 'tracks\test_tracks.py') | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host 'RACE TRACK CHECK FAILED'; Write-CheckTime 'tracks'; exit 1 }
}
else { Write-Host 'Race track check SKIPPED: uv with shapely is not on this PC (uv run --no-project --with shapely python scripts\tracks\test_tracks.py fetches it).' }

# Every script under scripts\ must parse: a broken parameter list stops a review lane that runs it.
$ParseErrors = 0
foreach ($Script in Get-ChildItem (Join-Path $Root 'scripts') -Recurse -Filter *.ps1) {
    $Tokens = $null; $Errors = $null
    [System.Management.Automation.Language.Parser]::ParseFile($Script.FullName, [ref]$Tokens, [ref]$Errors) | Out-Null
    foreach ($E in $Errors) { $ParseErrors++; Write-Host "SCRIPT PARSE ERROR $($Script.Name):$($E.Extent.StartLineNumber): $($E.Message)" }
}
if ($ParseErrors -gt 0) { Write-Host 'SCRIPTS DO NOT PARSE'; Write-CheckTime 'script-parse'; exit 1 }

# The build is skipped when nothing it compiles changed since the last good build here: the
# stamp is a hash of every file's path, size and time under Source\ (and Plugins\), the
# .uproject and the engine's build version, written after Build.bat succeeds.
$BuildStamp = Join-Path $Root 'Saved\CheckBuild.stamp'
function Get-BuildStamp {
    $Files = @(Get-ChildItem (Join-Path $Root 'Source') -Recurse -File)
    $Files += @(Get-ChildItem $Root -Filter '*.uproject' -File)
    $PluginDir = Join-Path $Root 'Plugins'
    if (Test-Path $PluginDir) { $Files += @(Get-ChildItem $PluginDir -Recurse -File | Where-Object { $_.FullName -notmatch '\\(Binaries|Intermediate)\\' }) }
    $EngineVersion = Join-Path $EngineDir 'Engine\Build\Build.version'
    if (Test-Path $EngineVersion) { $Files += Get-Item $EngineVersion }
    $Text = ($Files | Sort-Object FullName | ForEach-Object { '{0}|{1}|{2}' -f $_.FullName, $_.Length, $_.LastWriteTimeUtc.Ticks }) -join "`n"
    $Sha = [System.Security.Cryptography.SHA256]::Create()
    return [BitConverter]::ToString($Sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($Text))) -replace '-', ''
}

$Started = Get-Date
if (-not $NoBuild) {
    $Stamp = Get-BuildStamp
    $NoLibrary = @(Get-ModuleBinaries $Root | Where-Object { -not (Test-Path -LiteralPath $_.Binary) })
    if (-not $ForceBuild -and $NoLibrary.Count -eq 0 -and (Test-Path $BuildStamp) -and ((Get-Content $BuildStamp -Raw).Trim() -eq $Stamp)) {
        Write-Host 'Build skipped: nothing under Source\ or in the .uproject changed since the last good build (-ForceBuild builds anyway).'
    }
    else {
        # A build needs several GB on the checkout's drive; a full disk fails the build halfway
        # ("not enough space on the disk") and slows every running game. Stop early with a clear message.
        $Drive = Get-PSDrive -Name ((Split-Path -Qualifier $Root).TrimEnd(':'))
        $FreeGB = [math]::Round($Drive.Free / 1GB, 1)
        if ($FreeGB -lt 12) {
            Write-Host 'NO BUILD WAS MADE: scripts\preflight.ps1 will refuse to run on the old binary until a build succeeds.'
            throw "Only $FreeGB GB free on $($Drive.Name): (a build needs about 12 GB). Free space first: scripts\clean-lane.ps1, or remove finished worktrees (git worktree remove)."
        }
        $BuildArgs = @('OSDSEditor', 'Win64', 'Development', "-Project=$Project", '-WaitMutex', '-NoHotReloadFromIDE')
        # One build at a time on this PC: queue behind another session's build instead of failing
        # with "Build.bat is already running" (exit 4). A real build failure still fails. The GPU-test
        # throttle is read after the wait, since a game may have started or ended meanwhile (issue #69).
        $Throttle = {
            $Impact = Get-LowImpactSettings -GpuTestRunning (Test-GpuTestLockHeld)
            Set-CheckImpact $Impact
            if ($Impact.Throttle) { Write-Host "A GPU test is running: building at $($Impact.Priority) priority with at most $($Impact.MaxParallelActions) parallel actions." }
            $Compiles = Get-CompileCount -GpuTestLimit $Impact.MaxParallelActions
            Write-Host $Compiles.Text
            if ($Compiles.Limit) { "-MaxParallelActions=$($Compiles.Limit)" }
        }
        $BuildStart = Get-Date
        try { $BuildExit = Invoke-LockedBuild -BuildBat $BuildBat -BuildArgs $BuildArgs -Why "build on $Root" -TimeoutMinutes $LockTimeoutMinutes -AfterLock $Throttle }
        finally { Set-CheckImpact (Get-LowImpactSettings -GpuTestRunning $false) }
        $Timing.Build = ((Get-Date) - $BuildStart).TotalSeconds
        if ($BuildExit -ne 0) { Write-Host 'BUILD FAILED'; Remove-Item $BuildStamp -ErrorAction SilentlyContinue; Write-CheckTime 'build-failed'; exit 1 }
        # Hash again after the build, in case a file changed while it ran (then the next run builds).
        New-Item -ItemType Directory -Force (Split-Path $BuildStamp) | Out-Null
        if ((Get-BuildStamp) -eq $Stamp) { Set-Content -Encoding ascii $BuildStamp $Stamp }
    }
}

$Log = Join-Path $Root "Saved\Logs\$LogName"
$TimedOut = $false
$LockStart = Get-Date
$Timing.Slots = Get-HeadlessSlotCount -Requested $Slots
if (-not (Enter-HeadlessSlot -Slots $Timing.Slots -TimeoutMinutes $LockTimeoutMinutes -Why "tests on $Root")) { $Timing.LockWait += ((Get-Date) - $LockStart).TotalSeconds; Write-CheckTime 'lock-timeout'; exit 1 }
$Timing.LockWait += ((Get-Date) - $LockStart).TotalSeconds
$TestStart = Get-Date
try {
    # After the wait for a slot: until then the log of the run before can be read where it was.
    try { $Kept = Save-EarlierLog $Log } catch { Write-Host "$($_.Exception.Message) Give this run its own -LogName."; Write-CheckTime 'log-busy'; exit 1 }
    if ($Kept) { Write-Host "The log of the run before is kept: $Kept" }
    Write-Host "Running automation tests: $Filter ($Tier tier)$(if ($CVars) { " with $CVars" })"
    $RunCmds = Get-TestExecCmds -Filter $Filter -Tier $Tier -CVars $CVars
    # Without the MCP plugins the test editor never listens on port 8000 (the main checkout's
    # user settings auto-start the server), so it can run beside an MCP session.
    # -nosound: a change of Windows' output device during a run logs an engine error
    # (FAudioMixerWasapi::PostDeviceSwap), which failed whichever test was running.
    $ArgLine = "`"$Project`" `"-ExecCmds=$RunCmds`" -unattended -nopause -nullrhi -nosound -nosplash -DisablePlugins=ModelContextProtocol `"-log=$LogName`" `"-testexit=Automation Test Queue Empty`""
    # Skip the editor's start-up call to Unreal Build Tool (-Mode=ValidatePlatforms): it queues on
    # UBT's PC-wide mutex, so a build in another checkout held a test start up to 84 s. Tests only
    # need Win64, so the platform SDK check has nothing to tell them.
    $env:UE_SKIP_UBT_SDK_SETUP = '1'
    $TestImpact = Get-LowImpactSettings -GpuTestRunning (Test-GpuTestLockHeld)
    if ($TestImpact.Throttle) { Write-Host "A GPU test is running: the test editor starts at $($TestImpact.Priority) priority." }
    Set-CheckImpact $TestImpact
    $P = Start-Process -FilePath $Editor -ArgumentList $ArgLine -PassThru -WindowStyle Hidden
    if ($TestImpact.Throttle) { try { $P.PriorityClass = $TestImpact.Priority } catch { } }
    # Wait in short steps to sample the editor's peak memory (working set) on the way.
    $Deadline = $TestStart.AddMinutes($TimeoutMinutes)
    $Peak = 0
    while (-not $P.WaitForExit(2000)) {
        try { $P.Refresh(); if ($P.PeakWorkingSet64 -gt $Peak) { $Peak = $P.PeakWorkingSet64 } } catch { }
        if ((Get-Date) -gt $Deadline) {
            Stop-ProcessTree -ProcessId $P.Id
            [void]$P.WaitForExit(15000) # the log is read next
            $TimedOut = $true
            break
        }
    }
    $Timing.Test = ((Get-Date) - $TestStart).TotalSeconds
    $Timing.PeakGB = [math]::Round($Peak / 1GB, 1)
    # Read before the slot is free: the next run of this checkout moves the log away.
    $HasLog = Test-Path $Log
    $Lines = @(if ($HasLog) { Get-Content $Log })
}
finally { Exit-HeadlessSlot; Set-CheckImpact (Get-LowImpactSettings -GpuTestRunning $false) }
if ($TimedOut) { Write-Host "TIMED OUT: the test run did not quit in $TimeoutMinutes min and was stopped (log: $Log). What finished before that:" }
if (-not $HasLog) { Write-Host "No log at ${Log}: the editor did not run."; Write-CheckTime $(if ($TimedOut) { 'timeout' } else { 'no-log' }); exit 1 }

$Read = Read-TestResults $Lines
$Results = $Read.Results
$Failures = $Read.Failures
# Errors the game logged outside a failed expectation (the ScriptErrorGuard principle).
$Logged = $Lines | Where-Object { $_ -match 'Ensure condition failed|Fatal error|LogOSDS\w*: Error:' }

$Passed = @($Results | Where-Object { $_.Result -eq 'Success' }).Count
$Seconds = [int]((Get-Date) - $Started).TotalSeconds
# Every error, not the first few: three lines a test hid two failing tracks (issue #264).
foreach ($F in $Failures) {
    Write-Host "FAILED $($F.Path) ($($F.Errors.Count) errors)"
    foreach ($E in $F.Errors) { Write-Host "    $E" }
}
foreach ($L in $Logged) { Write-Host "LOGGED ERROR $L" }
foreach ($L in $Lines) {
    if ($L -match 'Test Skipped\. Name=\{[^}]*\} Reason=\{(.*)\} Path=\{([^}]*)\}') { Write-Host "SKIPPED $($Matches[2]): $($Matches[1])" }
}
# Every minute in the fast tier is paid many times a day: a slow test belongs in Config\Tests\Tags.ini, or made smaller.
if ($Tier -eq 'fast') {
    foreach ($Slow in @(Get-SlowTests $Lines)) { Write-Host ('SLOW IN FAST {0:N0} s {1}' -f $Slow.Seconds, $Slow.Path) }
}
$Timing.Passed = $Passed; $Timing.Failed = $Failures.Count
# A crashed editor stops the queue: the tests that finished can all have passed.
$Broken = Get-TestRunBrokenReasons $Lines
if ($Broken.Count -gt 0) {
    foreach ($B in $Broken) { Write-Host "BROKEN RUN $B" }
    Write-CheckTime $(if ($TimedOut) { 'timeout' } else { 'crashed' })
    Write-Host ("{0} passed, {1} failed before the run broke (log: {2})" -f $Passed, $Failures.Count, $Log)
    Write-Host 'CHECKS FAILED (the test run did not finish)'
    exit 1
}
# Every test finished, but the editor did not quit in time.
if ($TimedOut) { Write-CheckTime 'timeout'; Write-Host ("{0} passed, {1} failed, then the time ran out (log: {2})" -f $Passed, $Failures.Count, $Log); Write-Host 'CHECKS FAILED (timed out)'; exit 1 }
if ($Results.Count -eq 0) { Write-Host "No test results in $Log (no test matched '$Filter'?)."; Write-CheckTime 'no-results'; exit 1 }
Write-CheckTime $(if ($Failures.Count -gt 0 -or @($Logged).Count -gt 0) { 'failed' } else { 'passed' })
Write-Host ("{0} passed, {1} failed, {2} logged errors in {3} s (log: {4})" -f $Passed, $Failures.Count, @($Logged).Count, $Seconds, $Log)
if ($Failures.Count -gt 0 -or @($Logged).Count -gt 0) { Write-Host 'CHECKS FAILED'; exit 1 }
# The fast tier starts no game: the view check (a GPU game) runs in the full tier only.
if (-not $NoViewCheck -and $Tier -ne 'fast') {
    & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'viewcheck.ps1') -EngineDir $EngineDir -LockTimeoutMinutes $LockTimeoutMinutes | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host 'CHECKS FAILED (view check)'; exit 1 }
}
# A run with changed console variables does not prove the shipped ones.
if ($CVars) { Write-Host "CHECKS PASSED (with $CVars)"; exit 0 }
# The Stop hook (scripts/hooks/claude_guard.py) compares this file's time with the Source files.
$PassStamp = Join-Path $Root 'Saved\Checks\last-pass.txt'
New-Item -ItemType Directory -Force -Path (Split-Path $PassStamp) | Out-Null
Set-Content -Path $PassStamp -Value ('{0} {1} {2} {3}' -f (Get-Date -Format s), (& git -C $Root rev-parse --short HEAD 2>$null), $Tier, $Filter) -Encoding ascii
# The proof for release.ps1. last-pass.txt cannot serve: the next fast run writes over it.
if ($Whole) {
    $NoProof = @(Get-NoProofReasons $Before (Get-CodeState $Root) $(if ($NoBuild) { Get-StaleBinary -Root $Root }))
    if ($NoProof.Count) { Write-Host "No release proof written: $($NoProof -join '; ')." }
    else { Write-FullPass $Root $Before.Commit; Write-Host "Release proof written for $($Before.Commit)." }
}
Write-Host 'CHECKS PASSED'
exit 0
