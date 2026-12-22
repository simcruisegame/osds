<#
.SYNOPSIS
  Launch the game for a test and keep what it really showed, for a review before anyone says "it works".

.DESCRIPTION
  Starts one game (editor binaries, -game, the game's top graphics preset by default, native display size,
  driver's seat, the one-editor lock) at a hero road or any start, with the view check and the
  pre-flight robot driving for -Seconds with -OsdsReview. The game quits itself; a game that
  hangs is stopped after -TimeoutMinutes, and a crash or a hang still gives a run folder and a
  FAIL. In Saved\Review\<yyyyMMdd-HHmm>-<commit>\<name>\ it keeps:
    review\NNN-<t>s-<event>.png + .json   full-size frames at the start, every 5 s and at each
                                          event, with the true speed, rpm, stick and wheel angles
    review\crops\                         steering wheel, cluster, mirrors and windscreen close-ups
    video.mp4, sheet.png                  the 10 fps video and a 4 x 3 contact sheet
    game.log, cmdline.txt, run.txt, gpu.txt, crash\ (on a crash), preflight.json, review.json
    review.md                             the fault list; the numbers fill some verdicts
  Then look at the frames and the crops, write a verdict (PASS, FAIL or N/A) for every TODO item
  and your name in review.md, and run scripts\review-check.ps1 on the folder.

.PARAMETER Road
  ocean-drive (default, offline), dragon, nebraska or big-sur. Or give -Start.
.PARAMETER Start
  lat,lon for any other place (with -StartRoad to pick the road).
.PARAMETER ExtraArgs
  More game arguments, for example '-OsdsPreflightKeen' or '"-ExecCmds=osds.Mirrors 0"'.
.PARAMETER Resolution
  Native display size (default) or WxH, such as 1920x1080. With -ShowWindow, an explicit size uses a window.
.PARAMETER TimingOnly
  Measure the drive without review capture and write timing.json. Run a visual review separately.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\launch-review.ps1
  powershell -ExecutionPolicy Bypass -File scripts\launch-review.ps1 -Road dragon -Car mustang65 -Name dragon-steering
#>
param(
    # Show the game's window (default: off screen, -RenderOffScreen, nothing on the desktop).
    [switch]$ShowWindow,
    [string]$Road = 'ocean-drive',
    [string]$Start = '',
    [string]$StartRoad = '',
    [string]$Car = 'nb2001_lowered',
    [int]$Seconds = 60,
    [string]$Graphics = 'ultra',
    [string]$Utc = '2026-11-12T17:00:00Z',
    [string]$Name = '',
    [string[]]$ExtraArgs = @(),
    [string]$EngineDir = $(if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.8' }),
    [int]$TimeoutMinutes = 20,
    [int]$LockTimeoutMinutes = 120,
    [string]$OutRoot = '',
    # Leave out the cockpit steer test that runs first with the car at rest.
    [switch]$NoCockpit,
    [switch]$TimingOnly,
    # Random US places: N launches, one place type each (desert, mountains, plains, forest, coast,
    # suburb, small town, city), 45 s each, seeded (-Seed; 0 picks one and prints it).
    [int]$RandomUS = 0,
    [int]$Seed = 0,
    # The review sheet's kind (random runs add their own items).
    [string]$SheetKind = 'launch',
    # A test case in the same launch: 'standstill' (-OsdsStandstillTest) or 'speed' (-OsdsSpeedTest).
    # 'fallback': forced tile failures ahead of the start (-OsdsFailTiles). 'eye' and 'eyeoff': a live drive
    # (no -OsdsNoLive) with the satlas_landcover scan eye on, or off.
    [ValidateSet('', 'standstill', 'speed', 'fallback', 'eye', 'eyeoff')][string]$Case = '',
    # Tiles for -Case fallback (x_y, comma separated): the two north of Ocean Drive's start tile.
    [string]$FailTiles = '18180_27907,18181_27907',
    # A cooked package's game exe (scripts\package.ps1 output) in place of the editor: shipped shaders.
    [string]$GameExe = '',
    # An Unreal Insights trace of the whole run (cpu, frame, bookmark) as trace.utrace in the run's folder.
    [switch]$Trace,
    # The start pick's random seed (-OsdsStartSeed=), to repeat a start exactly; 0: the game's own.
    [int]$StartSeed = 0,
    # The gap-acceptance case: the robot stops at the first stop line ahead, holds this many seconds, then pulls out
    # (-OsdsPreflightStopAtJunction=). 0: off.
    [int]$StopAtJunction = 0,
    [string]$Resolution = 'native',
    # Show what players see: saved live answers, the sharpened ground, and the far, high and seat views (scripts\preflight.ps1
    # -PlayerMode). With -TimingOnly the answers are only replayed, so run it once without first.
    [switch]$PlayerMode,
    # The saved live answers to use; a new name saves new ones.
    [string]$LiveSet = 'default'
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
. (Join-Path $PSScriptRoot 'ReviewLib.ps1')
. (Join-Path $PSScriptRoot 'GpuPower.ps1')
. (Join-Path $PSScriptRoot 'ScreenInfo.ps1')
$Root = Split-Path -Parent $PSScriptRoot
$Project = Join-Path $Root 'OSDS.uproject'
$Editor = Join-Path $EngineDir 'Engine\Binaries\Win64\UnrealEditor.exe'
if ($GameExe) { if (-not (Test-Path $GameExe)) { Write-Host "No cooked game at $GameExe (scripts\package.ps1)."; exit 2 }; $Editor = $GameExe }
if (-not (Test-Path $Editor)) { Write-Host "No Unreal Editor at $Editor (set -EngineDir or UE_ROOT)."; exit 2 }
# Each of the three views needs enough timed frames after the warm-up, as in preflight.ps1. Random places drive 45 s.
if ($PlayerMode -and $RandomUS -le 0 -and $Seconds -lt 25) { Write-Host 'With -PlayerMode a drive needs at least 25 seconds (-Seconds 25).'; exit 2 }
$Ffmpeg = if (!$TimingOnly) { Find-Ffmpeg }

if ($RandomUS -gt 0) {
    # Random places: one launch each with this script, a real photo near each point where Commons
    # has one, and a summary table random-us.md.
    . (Join-Path $PSScriptRoot 'RandomPlaces.ps1')
    if ($Seed -eq 0) { $Seed = Get-Random -Minimum 1 -Maximum 999999 }
    $Places = Get-RandomUSPlaces -Count $RandomUS -Seed $Seed
    if (-not $OutRoot) { $OutRoot = (Get-ReviewRoot $Root) + "-random-$Seed" }
    New-Item -ItemType Directory -Force $OutRoot | Out-Null
    Write-Host "Random US review: $RandomUS places, seed $Seed -> $OutRoot"
    $Q = [string][char]96
    $TimingSwitch = if ($TimingOnly) { ' -TimingOnly' } else { '' }
    $Table = @("# Random US review, seed $Seed", '', "Repeat it: ${Q}scripts\launch-review.ps1 -RandomUS $RandomUS -Seed $Seed$TimingSwitch${Q}. Commit $(Get-ReviewCommit $Root).", '',
        '| # | Place type | Requested point (lat, lon) | Actual drive start (lat, lon) | Road | Car placed after (s) | Game result | Frame p95 (ms) | Photo | Run |', '|---|---|---|---|---|---|---|---|---|---|')
    $ChildArgs = @(
        if ($TimingOnly) { '-TimingOnly' }
        if ($ShowWindow) { '-ShowWindow' }
        '-Resolution'; $Resolution
        if ($PlayerMode) { '-PlayerMode'; '-LiveSet'; $LiveSet }
        if ($GameExe) { '-GameExe'; $GameExe }
    )
    $TimingFailed = $false
    foreach ($Pl in $Places) {
        $Name = "random-$($Pl.Index)-$($Pl.Type)"
        $ChildStarted = [datetime]::UtcNow
        Write-Host "  $Name at $($Pl.Lat), $($Pl.Lon)"
        & powershell -ExecutionPolicy Bypass -File $PSCommandPath -Start "$($Pl.Lat),$($Pl.Lon)" -Car $Car -Seconds 45 -Graphics $Graphics -Utc $Utc -Name $Name `
            -OutRoot $OutRoot -NoCockpit -SheetKind 'random' -TimeoutMinutes $TimeoutMinutes -LockTimeoutMinutes $LockTimeoutMinutes @ChildArgs | Out-Null
        $ChildExit = $LASTEXITCODE
        $Dir = Join-Path $OutRoot $Name
        $GameLog = Join-Path $Dir 'game.log'
        $Placed = if (Test-Path $GameLog) { Select-String -Path $GameLog -Pattern 'Car placed (on (.+?) )?at .*? after ([\d.]+) s' | Select-Object -First 1 } else { $null }
        $Road = if ($Placed -and $Placed.Matches[0].Groups[2].Value) { $Placed.Matches[0].Groups[2].Value } else { '-' }
        $Load = if ($Placed) { $Placed.Matches[0].Groups[3].Value } else { '-' }
        $PreFile = Join-Path $Dir 'preflight.json'
        $Pre = if (Test-Path $PreFile) { Get-Content $PreFile -Raw | ConvertFrom-Json } else { $null }
        $DriveStart = if ($Pre -and $Pre.drive_start) { '{0:F5}, {1:F5}' -f $Pre.drive_start.lat, $Pre.drive_start.lon } else { '-' }
        $Photo = if (!$TimingOnly) { Save-CommonsPhoto -RunDir $Dir -Lat $Pl.Lat -Lon $Pl.Lon }
        if ($Photo -and (Test-Path (Join-Path $Dir 'review.md'))) { Add-Content -Encoding utf8 (Join-Path $Dir 'review.md') @('', '## Real photo', '', "photo.jpg: $Photo") }
        $Result = if ($Pre) { $Pre.result + $(if ($Pre.reasons -ne 'ok') { " ($($Pre.reasons))" } else { '' }) } else { 'no result' }
        $P95 = if ($Pre) { $Pre.frame_p95_ms } else { '-' }
        if ($TimingOnly) {
            $TimingFile = Join-Path $Dir 'timing.json'
            $TimingItem = Get-Item -LiteralPath $TimingFile -ErrorAction SilentlyContinue
            $Timing = if ($TimingItem -and $TimingItem.LastWriteTimeUtc -ge $ChildStarted) { Get-Content -LiteralPath $TimingFile -Raw | ConvertFrom-Json }
            $Result = if ($Timing) { "$($Timing.result) ($($Timing.reasons))" } else { 'no timing receipt' }
            $TimingFailed = $TimingFailed -or $ChildExit -ne 0 -or $Timing.result -ne 'PASS'
        }
        $PhotoCell = if ($Photo) { 'photo.jpg' } else { 'none near' }
        $RunFile = if ($TimingOnly) { 'timing.json' } else { 'review.md' }
        $Table += "| $($Pl.Index) | $($Pl.Type) | $($Pl.Lat), $($Pl.Lon) | $DriveStart | $Road | $Load | $Result | $P95 | $PhotoCell | [$Name]($Name/$RunFile) |"
        Write-Host "    road $Road, placed after $Load s, $Result"
    }
    if (!$TimingOnly) { $Table += @('', 'Look at each run''s review\ frames (and photo.jpg where there is one) and fill each review.md, then run scripts\review-check.ps1 on this folder.') }
    $Table | Set-Content -Encoding utf8 (Join-Path $OutRoot 'random-us.md')
    Write-Host "Summary: $(Join-Path $OutRoot 'random-us.md') (seed $Seed)"
    if ($TimingFailed) { exit 1 }
    exit 0
}

$Places = @{
    'ocean-drive' = @('-OsdsBundledStart')
    'dragon'      = @('-OsdsStart=35.4792763,-83.9327265', '"-OsdsStartRoad=Calderwood Highway"')
    'nebraska'    = @('-OsdsStart=40.56724,-96.5909', '"-OsdsStartRoad=Princeton Road"')
    'big-sur'     = @('-OsdsStart=36.363197,-121.900041', '"-OsdsStartRoad=Cabrillo Highway"')
}
if ($Start) {
    $PlaceArgs = @("-OsdsStart=$Start") + @(if ($StartRoad) { "`"-OsdsStartRoad=$StartRoad`"" })
    if (-not $Name) { $Name = "start-$($Start -replace '[^0-9.-]', '_')-$Car" }
} elseif ($Places.ContainsKey($Road)) {
    $PlaceArgs = $Places[$Road]
    if (-not $Name) { $Name = "$Road-$Car" }
} else { Write-Host "Unknown road $Road (ocean-drive, dragon, nebraska, big-sur) and no -Start"; exit 2 }

if (-not $OutRoot) { $OutRoot = Get-ReviewRoot $Root }
$RunDir = Join-Path $OutRoot $Name
New-Item -ItemType Directory -Force $RunDir | Out-Null
$Log = Join-Path $RunDir 'game.log'
# The game mutes itself while its window is not in front, so audio.wav came out silent (-91 dB) when
# another window had the focus. The unfocused-volume flag below keeps the sound; a later -ini in ExtraArgs wins.
# A game run needs no platform SDK check: skip the start-up call to Unreal Build Tool.
$env:UE_SKIP_UBT_SDK_SETUP = '1'
$WindowArgs = if ($ShowWindow -and $Resolution -ne 'native') { @('-Windowed') } else { @(Get-TestWindowArgs $ShowWindow) }
$GameArgs = @(if ($GameExe) { '-OsdsWorld' } else { "`"$Project`"", '-game', '-OsdsWorld', '-log' }) + @(if ($Case -notin 'eye', 'eyeoff' -and -not $PlayerMode) { '-OsdsNoLive' }) + @(if (-not $PlayerMode) { '-OsdsNoNeural' }) + @(if ($PlayerMode) { Get-PlayerModeArgs -Record:(-not $TimingOnly) -Set $LiveSet }) + @("-OsdsGraphics=$Graphics", "-OsdsUtc=$Utc",
    "-OsdsCar=$Car", '-OsdsViewCheck', '-OsdsPreflight', '-OsdsReview', "-OsdsPreflightRoad=$Name", "-OsdsPreflightSeconds=$Seconds",
    "`"-OsdsPreflightOut=$RunDir`"", '-NoLiveCoding', '-nosplash', '-unattended', "`"-abslog=$Log`"") + @($WindowArgs) + @(Get-TestResolution $Resolution) + @('-ini:Engine:[Audio]:UnfocusedVolumeMultiplier=1.0') + $PlaceArgs + $TimedDriveArgs + $ExtraArgs + @(switch ($Case) { 'fallback' { "-OsdsFailTiles=$FailTiles" } 'eye' { '-OsdsScanEye=satlas_landcover' } 'standstill' { '-OsdsStandstillTest' } 'speed' { '-OsdsSpeedTest' } }) + @(if (-not $NoCockpit) { '-OsdsCockpitTest' }) + @(if ($StartSeed -gt 0) { "-OsdsStartSeed=$StartSeed" }) + @(if ($StopAtJunction -gt 0) { "-OsdsPreflightStopAtJunction=$StopAtJunction" }) + @(if ($Trace) { '-trace=cpu,gpu,frame,bookmark,log', "`"-tracefile=$(Join-Path $RunDir 'trace.utrace')`"" })
if ($TimingOnly) {
    $GameArgs = @($GameArgs | Where-Object { $_ -notin @('-OsdsReview', '-OsdsCockpitTest') }) + @('-OsdsPreflightNoFrames')
}
elseif ($ShowWindow) {
    $GameArgs += '-OsdsAsyncPreflight'
}
$CommandLine = "`"$Editor`" " + ($GameArgs -join ' ')

if (-not (Enter-EditorLock -GpuTest -TimeoutMinutes $LockTimeoutMinutes -Why "launch review $Name on $Root")) { exit 1 }
$Started = Get-Date
$TimedOut = $false
$ExitCode = -1
$ScreenBefore = Get-ScreenInfo
$PowerLog = Start-GpuPowerLog $RunDir
try {
    Write-Host "Launch review: $Name -> $RunDir"
    $P = Start-Process -FilePath $Editor -ArgumentList ($GameArgs -join ' ') -PassThru
    if (-not $P.WaitForExit($TimeoutMinutes * 60 * 1000)) {
        Stop-ProcessTree -ProcessId $P.Id
        $TimedOut = $true
    } else { $ExitCode = $P.ExitCode }
}
finally { $Power = Stop-GpuPowerLog $PowerLog; Exit-EditorLock }
Write-Host "  $(Get-GpuPowerText $Power)"

$Evidence = Save-ReviewEvidence -RunDir $RunDir -Root $Root -Log $Log -CommandLine $CommandLine -Started $Started -TimedOut $TimedOut -ExitCode $ExitCode
$Receipt = Get-ReviewPreflightReceipt (Join-Path $RunDir 'preflight.json') $Name $Started
$Screen = Save-ScreenVerdict $RunDir $ScreenBefore $Receipt
Write-Host "  $(Get-ScreenText $Screen)"
if ($TimingOnly) {
    $Failures = @(
        if ($Evidence.Crashed) { 'crash' }
        if ($Evidence.Hung) { 'hang' }
        if ($ExitCode -ne 0) { "exit-$ExitCode" }
        if (!$Receipt) { 'no-fresh-PREFLIGHT-receipt' } else { Get-ReviewTimingReasons $Receipt }
        if ($PlayerMode -and $Receipt) { Get-PlayerViewReasons $Receipt }
        if ($PlayerMode) { Get-LiveWeatherReasons $Log }
    )
    $TimingResult = if ($Failures.Count) { 'FAIL' } else { 'PASS' }
    $TimingReasons = if ($Failures.Count) { $Failures -join ',' } else { 'ok' }
    $Timing = [pscustomobject]@{
        result = $TimingResult; reasons = $TimingReasons; timed_frames = $Receipt.timed_frames
        frame_p95_ms = $Receipt.frame_p95_ms; hitches_over_100ms = $Receipt.hitches_over_100ms
        hitches_in_warmup = $Receipt.hitches_in_warmup; hitch_times = @($Receipt.hitch_times | Where-Object { $_ })
        loading_hitches = $Receipt.loading_hitches; loading_hitch_times = @($Receipt.loading_hitch_times | Where-Object { $_ })
        views = @($Receipt.views | Where-Object { $_ })
        frame_p50_ms = $Receipt.frame_p50_ms; screen = $Screen
    }
    $Timing | ConvertTo-Json -Depth 5 | Set-Content -Encoding utf8 (Join-Path $RunDir 'timing.json')
    Write-Host "TIMING $TimingResult road=$Name frame_p95_ms=$($Timing.frame_p95_ms) hitches=$($Timing.hitches_over_100ms) reasons=$TimingReasons $(Get-HitchTimeText $Receipt)$(if ($Screen.verdict -ne 'free') { " SPEED NOT COMPARABLE: $(Get-ScreenText $Screen)" })"
    if ($LoadingText = Get-LoadingFreezeText $Receipt) { Write-Host "  $LoadingText" }
    if ($Failures.Count) { exit 1 }
    exit 0
}
$HasLog = Test-Path -LiteralPath $Log -PathType Leaf
$Line = if ($HasLog) { Select-String -LiteralPath $Log -Pattern 'PREFLIGHT (PASS|FAIL) .*' | Select-Object -Last 1 } else { $null }
$Result = if ($Line) { $Line.Matches[0].Groups[1].Value } else { '' }
$Reasons = if ($Line -and $Line.Matches[0].Value -match 'reasons=(\S+)') { $Matches[1] } else { '' }
$Receipt = $null
if ($GameExe -and !$HasLog -and $ExitCode -eq 0 -and !$Evidence.Hung -and !$Evidence.Crashed) {
    $Receipt = Get-ReviewPreflightReceipt (Join-Path $RunDir 'preflight.json') $Name $Started
    if ($Receipt) {
        $Result = $Receipt.result
        $Reasons = $Receipt.reasons
    }
}
if ($Evidence.Crashed -or $Evidence.Hung -or -not $Result) {
    $Result = 'FAIL'
    $Missing = if (!$Line -and !$Receipt) {
        if ($GameExe -and !$HasLog) { 'no-fresh-PREFLIGHT-receipt' } else { 'no-PREFLIGHT-line' }
    }
    $Reasons = (@($Reasons) + @(if ($Evidence.Crashed) { 'crash' }) + @(if ($Evidence.Hung) { 'hang' }) + @($Missing) | Where-Object { $_ }) -join ','
}
if ($Result -eq 'PASS') {
    if (!$Receipt) { $Receipt = Get-ReviewPreflightReceipt (Join-Path $RunDir 'preflight.json') $Name $Started }
    $TimingFailures = @(if ($Receipt) { Get-ReviewFrameTimingReasons $Receipt } else { 'no-fresh-PREFLIGHT-receipt' })
    if ($TimingFailures.Count) {
        $Result = 'FAIL'
        $Reasons = $TimingFailures -join ','
        Write-Host "  FAIL: $Reasons"
    }
}
if ($PlayerMode) {
    # A person judges these pictures: they must be the ones a player sees.
    if (!$Receipt) { $Receipt = Get-ReviewPreflightReceipt (Join-Path $RunDir 'preflight.json') $Name $Started }
    $PictureFailures = @(if ($Receipt) { Get-PlayerPictureReasons $Receipt $Log } else { Get-LiveWeatherReasons $Log })
    if ($PictureFailures.Count) {
        $Result = 'FAIL'
        $Reasons = (@($Reasons | Where-Object { $_ -and $_ -ne 'ok' }) + $PictureFailures) -join ','
        Write-Host "  FAIL: $($PictureFailures -join ',')"
    }
    if (!$HasLog) { Write-Host '  NOT CHECKED: this game wrote no log, so nothing says whether the live weather came. Look at the sky.' }
}

# The video, the contact sheet and the close-ups.
$Frames = Join-Path $RunDir 'frames'
$FrameCount = @(Get-ChildItem $Frames -Filter '*.jpg' -ErrorAction SilentlyContinue).Count
if ($Ffmpeg -and $FrameCount -gt 0) {
    & $Ffmpeg -hide_banner -loglevel error -y -framerate 10 -i (Join-Path $Frames '%05d.jpg') -c:v libx264 -pix_fmt yuv420p -crf 23 (Join-Path $RunDir 'video.mp4')
    $Every = [Math]::Max(1, [Math]::Floor($FrameCount / 12))
    & $Ffmpeg -hide_banner -loglevel error -y -i (Join-Path $Frames '%05d.jpg') -vf "select='not(mod(n\,$Every))',scale=426:-1,tile=4x3" -frames:v 1 -fps_mode vfr (Join-Path $RunDir 'sheet.png')
    if (Test-Path (Join-Path $RunDir 'video.mp4')) { Remove-Item -Recurse -Force $Frames }
}
$Crops = New-ReviewCrops -RunDir $RunDir -Ffmpeg $Ffmpeg
Write-ReviewSheet -RunDir $RunDir -Kind $SheetKind -Title $Name -Result $Result -Reasons $Reasons -Evidence $Evidence
Add-Content -Encoding utf8 (Join-Path $RunDir 'review.md') @('', '## Screen', '', (Get-ScreenText $Screen))

if ($HasLog) {
    foreach ($L in (Select-String -LiteralPath $Log -Pattern 'VIEWCHECK (PASS|FAIL)|COCKPIT (PASS|FAIL)|PREFLIGHT (PASS|FAIL)|REVIEW (STEERING|GAUGES)' -ErrorAction SilentlyContinue)) { Write-Host "  $(($L.Line -replace '^\[.*?\]\[.*?\]\w+: Display: ', '').Substring(0, [Math]::Min(260, ($L.Line -replace '^\[.*?\]\[.*?\]\w+: Display: ', '').Length)))" }
} elseif ($Receipt) {
    Write-Host "  PREFLIGHT $Result (packaged receipt) road=$($Receipt.road) place=$($Receipt.place) distance=$($Receipt.distance_m)m reasons=$Reasons"
}
$Shots = @(Get-ChildItem (Join-Path $RunDir 'review') -Filter '*.png' -ErrorAction SilentlyContinue).Count
Write-Host "Evidence: $Shots full-size frames, $Crops close-ups$(if ($Evidence.Crashed) { ', CRASH folder copied' })$(if ($Evidence.Hung) { ', HUNG and stopped' })"
Write-Host "REVIEW PENDING: look at $RunDir\review\ and review\crops\, write a verdict for every TODO in $RunDir\review.md, then:"
Write-Host "  powershell -ExecutionPolicy Bypass -File scripts\review-check.ps1 `"$RunDir`""
if ($Result -ne 'PASS') { exit 1 }
exit 0
