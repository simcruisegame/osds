<#
.SYNOPSIS
  Evidence and a review sheet for every game a script launches (dot-source this file).

.DESCRIPTION
  A test that only prints numbers can pass while the picture is wrong. Each launch keeps, in one
  run folder: the game log, the command line, the commit, the GPU and its driver, a crash's
  Saved\Crashes folder (minidump and CrashContext), and, from the pre-flight robot with
  -OsdsReview, full-size frames at the start, every 5 s and at each event, with a JSON
  sidecar each and close-up crops (steering wheel, instrument cluster, mirrors, windscreen).
  review.md lists a fixed set of faults. The numbers fill some verdicts; a person (or a Claude
  reviewer) looks at the frames and fills the others. A launch is reviewed only when every item
  has a verdict: PASS, FAIL or N/A.

  Functions:
    Get-ReviewRoot          Saved\Review\<yyyyMMdd-HHmm>-<commit> for this checkout
    Save-ReviewEvidence     log, command line, commit, GPU, crash folder -> the run folder
    New-ReviewCrops         close-ups from the sidecars' boxes (ffmpeg)
    Write-ReviewSheet       review.md with the fault list (numbers filled where they decide)
    Test-ReviewSheet        is every item decided? which items FAIL?
    Get-PlayerModeArgs      the game arguments of a drive that shows what players see
    Get-PlayerDriveReasons  why such a drive (recorded and timed) fails
    Get-PlayerPictureReasons  why the pictures of one such drive are not what a player sees
    Get-GaugeVerdict        the speedometer and the tachometer, each over its own samples
#>

# The speed gate, the same numbers as OsdsPreflightRules in Source\OSDS\Public\Gameplay\OsdsPreflight.h
# (the helper tests compare them): 30 frames a second for 95 % of the frames, and no freeze.
$script:MaxFrameP95Ms = 33.3
$script:MaxHitches = 0

# The freezes of a preflight.json with their time in the drive, longest first ('' for none, or an older file).
function Get-HitchTimeText {
    param($Stats, [int]$First = 5)
    if (!$Stats -or !$Stats.hitch_times) { return '' }
    $All = @($Stats.hitch_times | Sort-Object { [double]$_.ms } -Descending)
    $Text = @($All | Select-Object -First $First | ForEach-Object { "$($_.ms) ms at $($_.at_s) s" }) -join ', '
    if ([int]$Stats.hitches_in_warmup -gt 0) { $Text += " ($($Stats.hitches_in_warmup) before drive second 5)" }
    if ($All[0].cause) { $Text += "; the longest: $($All[0].cause)" }
    return $Text
}

# The freezes behind the loading screen, which no limit judges ('' for none, or an older file).
function Get-LoadingFreezeText {
    param($Stats)
    if (!$Stats -or [int]$Stats.loading_hitches -le 0) { return '' }
    $Longest = @($Stats.loading_hitch_times | Sort-Object { [double]$_.ms } -Descending)[0]
    $Text = "$($Stats.loading_hitches) freezes behind the loading screen (not judged)"
    if ($Longest) { $Text += ", the longest $($Longest.ms) ms $(-[double]$Longest.at_s) s before it went" }
    if ($Longest.cause) { $Text += ": $($Longest.cause)" }
    return $Text
}

# What recording costs a drive: the timed drive without recording judges these instead.
$script:RecordingCost = '^(slow-frames-([a-z]+-)?p95-[\d.]+ms|hitches-\d+-over-100ms|view-[a-z]+-timed-only-\d+-frames)$'
# The views of -OsdsPlayerViews that must each have their own speed (OsdsPreflightRules::PlayerViews).
$script:PlayerViews = @('far', 'high', 'seat')
# A dial fails when more than this share of its samples is off, and is not judged on fewer samples than this (estimates).
$script:MaxGaugeWrongShare = 0.05
$script:MinGaugeSamples = 30

$script:ReviewItems = @(
    @{ Key = 'launch';    Name = 'Launch: no crash, no hang, the game quit itself' },
    @{ Key = 'place';     Name = 'Right place, world loaded (not an empty or test-pad view)' },
    @{ Key = 'glitches';  Name = 'Glitches or flicker' },
    @{ Key = 'popin';     Name = 'Pop-in (tiles, buildings, cars appear near the car)' },
    @{ Key = 'objects';   Name = 'Missing or floating objects' },
    @{ Key = 'sky';       Name = 'White or black sky, exposure' },
    @{ Key = 'road';      Name = 'Road seams, gaps, steps' },
    @{ Key = 'gauges';    Name = 'Gauges: needles against the true speed and engine speed' },
    @{ Key = 'steering';  Name = 'Steering wheel: direction, ratio, smooth motion' },
    @{ Key = 'cockpit';   Name = 'Cockpit: gauges fixed while steering' },
    @{ Key = 'column';    Name = 'Steering wheel turns about its column' },
    @{ Key = 'car';       Name = 'Car body and wheels (clipping, wheels not turning or rolling)' },
    @{ Key = 'mirrors';   Name = 'Mirrors and windscreen view' },
    @{ Key = 'hud';       Name = 'HUD (readouts, place card, overlaps)' },
    @{ Key = 'traffic';   Name = 'Traffic (stuck, through each other, wrong lane)' },
    @{ Key = 'audio';     Name = 'Audio errors in the log' }
)
# Extra items for a random place anywhere in the US (launch-review.ps1 -RandomUS).
$script:RandomItems = @(
    @{ Key = 'holes';     Name = 'Missing ground or holes' },
    @{ Key = 'climate';   Name = 'Climate colours (no green desert, no neon fields, the season)' },
    @{ Key = 'floating';  Name = 'Floating or sunk objects' },
    @{ Key = 'trees';     Name = 'Trees and plants (shape, density, kind for the region)' },
    @{ Key = 'buildings'; Name = 'Buildings (missing, empty, wrong for the region)' },
    @{ Key = 'roads';     Name = 'Roads (missing, wrong shape or width, markings)' },
    @{ Key = 'frames';    Name = 'Slow frames' },
    @{ Key = 'load';      Name = 'Load: time to the first drivable frame, tile build hitches' },
    @{ Key = 'start';     Name = 'Start at the asked place (no fall-back to Miami Beach)' }
)

function Get-ReviewCommit([string]$Root) {
    $Commit = (& git -C $Root rev-parse --short HEAD).Trim()
    if (& git -C $Root status --porcelain --untracked-files=no -- Source Config Content) { $Commit += '-dirty' }
    return $Commit
}

function Get-ReviewRoot([string]$Root, [string]$Stamp = (Get-Date -Format 'yyyyMMdd-HHmm')) {
    return (Join-Path $Root "Saved\Review\$Stamp-$(Get-ReviewCommit $Root)")
}

function Find-Ffmpeg {
    $F = (Get-Command ffmpeg -ErrorAction SilentlyContinue).Source
    if (-not $F) {
        $Found = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter ffmpeg.exe -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($Found) { $F = $Found.FullName }
    }
    return $F
}

<#
  Keeps what a reviewer needs next to the frames. Returns @{ Crashed; CrashDirs; Hung }.
  -Log: the game log (copied in when it is outside RunDir). -Started: when the game started (crash
  folders newer than this are this run's). -TimedOut: the script stopped the game.
#>
function Save-ReviewEvidence {
    param([string]$RunDir, [string]$Root, [string]$Log, [string]$CommandLine, [datetime]$Started, [bool]$TimedOut, [int]$ExitCode = 0)
    New-Item -ItemType Directory -Force $RunDir | Out-Null
    $CommandLine | Set-Content -Encoding utf8 (Join-Path $RunDir 'cmdline.txt')
    @("commit $(Get-ReviewCommit $Root)", "branch $("$(& git -C $Root branch --show-current)".Trim())", "root $Root", "started $($Started.ToString('s'))", "exit $ExitCode", "timed_out $TimedOut") |
        Set-Content -Encoding utf8 (Join-Path $RunDir 'run.txt')
    $Gpu = @()
    foreach ($V in (Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue)) { $Gpu += "$($V.Name), driver $($V.DriverVersion)" }
    if ($Log -and (Test-Path $Log)) {
        $Gpu += (Select-String -Path $Log -Pattern 'Adapter Name|Driver Version|RHI.*Adapter|Using Default RHI|Chosen D3D12 Adapter' | Select-Object -First 6 | ForEach-Object { ($_.Line -replace '^\[.*?\]\[.*?\]', '').Trim() })
        $Dest = Join-Path $RunDir 'game.log'
        if ((Resolve-Path $Log).Path -ne $Dest) { Copy-Item $Log $Dest -Force }
    }
    $Gpu | Set-Content -Encoding utf8 (Join-Path $RunDir 'gpu.txt')
    $CrashDirs = @()
    $Crashes = Join-Path $Root 'Saved\Crashes'
    if (Test-Path $Crashes) {
        foreach ($D in (Get-ChildItem $Crashes -Directory | Where-Object { $_.LastWriteTime -ge $Started })) {
            $To = Join-Path $RunDir "crash\$($D.Name)"
            New-Item -ItemType Directory -Force $To | Out-Null
            Copy-Item (Join-Path $D.FullName '*') $To -Recurse -Force
            $CrashDirs += $To
        }
    }
    $LogText = if ($Log -and (Test-Path $Log)) { Get-Content $Log -Raw } else { '' }
    $Crashed = $CrashDirs.Count -gt 0 -or $LogText -match 'Fatal error|Unhandled Exception|=== Critical error ==='
    return @{ Crashed = $Crashed; CrashDirs = $CrashDirs; Hung = $TimedOut }
}

function Read-ReviewJson([string]$Path) {
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
    try {
        Get-Content -LiteralPath $Path -Raw -ErrorAction Stop | ConvertFrom-Json -ErrorAction Stop
    } catch {
        return $null
    }
}

function Get-ReviewPreflightReceipt {
    param([string]$Path, [string]$Road, [datetime]$Started, [switch]$AllowEmptyTiming)

    $File = Get-Item -LiteralPath $Path -ErrorAction SilentlyContinue
    if (!$File -or $File.PSIsContainer -or $File.LastWriteTimeUtc -lt $Started.ToUniversalTime()) { return $null }
    $Receipt = Read-ReviewJson $Path
    $TimedFrames = 0
    if ($Receipt.result -notin @('PASS', 'FAIL') -or $Receipt.road -ne $Road) { return $null }
    if (!$AllowEmptyTiming -and (![int]::TryParse([string]$Receipt.timed_frames, [ref]$TimedFrames) -or $TimedFrames -le 0)) { return $null }
    return $Receipt
}

function Get-ReviewTimingReasons($Receipt) {
    $Reasons = @($Receipt.reasons -split ',' | Where-Object { $_ -and $_ -ne 'ok' })
    if ($Receipt.result -eq 'FAIL' -and !$Reasons.Count) { 'preflight-failed-without-reason' }
    $Reasons | Where-Object { $_ -ne 'few-frames-0' }
    $Frames = 0
    if (![int]::TryParse([string]$Receipt.frames, [ref]$Frames) -or $Frames -ne 0) { 'unexpected-frame-capture' }
    Get-ReviewFrameTimingReasons $Receipt
}

function Get-ReviewFrameTimingReasons($Receipt) {
    $TimedFrames = 0
    # The minimum sample size matches OsdsPreflightRules::MinTimedFrames.
    if (![int]::TryParse([string]$Receipt.timed_frames, [ref]$TimedFrames) -or $TimedFrames -lt 100) { 'insufficient-timed-frames' }
    $P95 = 0.0
    if (![double]::TryParse([string]$Receipt.frame_p95_ms, [ref]$P95) -or $P95 -le 0 -or [double]::IsNaN($P95) -or [double]::IsInfinity($P95)) { 'invalid-frame-p95' }
}

function Get-PairedPreflightReasons {
    param($Visual, $Timing, $VisualSettings, $TimingSettings, [string]$Road, [string]$Car)
    if (!$Visual) { 'missing-visual-receipt' }
    if (!$Timing) { 'missing-timing-receipt' }

    if ($Visual) {
        if ($Visual.result -notin @('PASS', 'FAIL')) { 'invalid-visual-receipt' }
        $Reasons = @($Visual.reasons -split ',' | Where-Object { $_ -and $_ -ne 'ok' })
        if ($Visual.result -eq 'FAIL' -and !$Reasons.Count) { 'visual-failed-without-reason' }
        # The visual run keeps the exact-resolution captures and other drive checks. Its
        # frame stalls include the recording workload, so the paired gameplay run judges pacing.
        $Reasons | Where-Object { $_ -notmatch $script:RecordingCost }
        if ($Visual.road -ne $Road -or $Visual.car -ne $Car) { 'visual-drive-mismatch' }
        if (!$Visual.viewcheck_ran -or !$Visual.viewcheck_passed) { 'visual-viewcheck-not-passed' }
        if (!$Visual.frame_p95_ms -or $Visual.frames -le 0) { 'missing-visual-frames' }
        Get-ReviewFrameTimingReasons $Visual
    }
    if ($Timing) {
        if ($Timing.result -notin @('PASS', 'FAIL')) { 'invalid-timing-receipt' }
        Get-ReviewTimingReasons $Timing
        if ($Timing.road -ne $Road -or $Timing.car -ne $Car) { 'timing-drive-mismatch' }
        if ($Timing.viewcheck_ran) { 'unexpected-timing-viewcheck' }
        if ($Timing.frame_p95_ms -gt $script:MaxFrameP95Ms -and $Timing.reasons -notmatch 'slow-frames-p95-') { 'gameplay-p95-over-limit' }
        $Hitches = 0
        if (![int]::TryParse([string]$Timing.hitches_over_100ms, [ref]$Hitches) -or $Hitches -lt 0) { 'invalid-gameplay-hitch-count' }
        elseif ($Hitches -gt $script:MaxHitches -and $Timing.reasons -notmatch 'hitches-\d+-over-100ms') { 'gameplay-hitches-over-limit' }
    }
    if (!$VisualSettings -or $VisualSettings.preset -ne 'ultra' -or $VisualSettings.mode -ne 'visual' -or $VisualSettings.valid_for_sign_off -ne $true) { 'invalid-visual-settings' }
    if (!$TimingSettings -or $TimingSettings.preset -ne 'ultra' -or $TimingSettings.mode -ne 'gameplay' -or $TimingSettings.valid_for_sign_off -ne $true) { 'invalid-gameplay-settings' }
    if ($VisualSettings -and $TimingSettings -and
        ($TimingSettings.resolution -ne $VisualSettings.resolution -or $TimingSettings.native -ne $VisualSettings.native)) { 'timing-display-mismatch' }
    # The Ultra preset in OsdsGraphics.cpp updates live mirrors every second frame.
    if ($TimingSettings -and (!$TimingSettings.live_mirrors -or $TimingSettings.mirror_interval -ne 2)) { 'timing-mirror-settings' }
    if ($VisualSettings -and (!$VisualSettings.live_mirrors -or $VisualSettings.mirror_interval -ne 2)) { 'visual-mirror-settings' }

    if ($Visual -and $Timing) {
        $A = $Visual.drive_start
        $B = $Timing.drive_start
        if (!$A -or !$B -or $null -eq $A.lat -or $null -eq $A.lon -or $null -eq $B.lat -or $null -eq $B.lon -or
            [math]::Abs($A.lat - $B.lat) -gt 0.00002 -or [math]::Abs($A.lon - $B.lon) -gt 0.00002) { 'timing-start-mismatch' }
        if (!$Visual.drive_seconds -or !$Timing.drive_seconds -or [math]::Abs($Visual.drive_seconds - $Timing.drive_seconds) -gt 0.25) { 'timing-duration-mismatch' }
    }
}

<#
  A drive that shows what players see (issue #285): the live answers of the place, the sharpened ground, and the
  far, high and seat views. The answers are saved once for the whole PC, beside the map cache. -Record reads the
  ones that are missing; without it no live request leaves the game. A new -Set name saves new answers.
#>
function Get-PlayerModeArgs {
    param([switch]$Record, [string]$Set = 'default')
    if ($Set -notmatch '^[A-Za-z0-9.-]+$') { throw "Live set '$Set': letters, digits, dots and dashes only." }
    $Folder = Join-Path $env:LOCALAPPDATA "OSDS\live-answers\$Set"
    New-Item -ItemType Directory -Force $Folder | Out-Null
    # The quotes stand round the folder: a user folder can have a space in its name.
    return @('-OsdsPlayerViews', ('-OsdsLive{0}="{1}"' -f $(if ($Record) { 'Record' } else { 'Replay' }), $Folder))
}

<#
  Why a player drive fails: the recorded drive judges the picture and the driving, the timed one (no recording) the
  speed, for each view. The logs are the two drives' game logs, which name the live answers each one had.
#>
function Get-PlayerDriveReasons {
    param($Visual, $Timing, [string]$TimingLog = '', [string]$VisualLog = '')
    if (!$Visual) { 'missing-visual-receipt' }
    else {
        $Reasons = @($Visual.reasons -split ',' | Where-Object { $_ -and $_ -ne 'ok' })
        if ($Visual.result -eq 'FAIL' -and !$Reasons.Count) { 'visual-failed-without-reason' }
        $Reasons | Where-Object { $_ -notmatch $script:RecordingCost }
        Get-PlayerPictureReasons $Visual $VisualLog | ForEach-Object { "visual-$_" }
    }
    if (!$Timing) { 'missing-timing-receipt' }
    else {
        Get-ReviewTimingReasons $Timing | ForEach-Object { "timing-$_" }
        Get-PlayerViewReasons $Timing | ForEach-Object { "timing-$_" }
    }
    Get-LiveWeatherReasons $TimingLog
}

<# Why the pictures of a player drive are not what a player sees: a view that was never shown, or a sky without the live weather. #>
function Get-PlayerPictureReasons($Receipt, [string]$Log) {
    Get-PlayerViewReasons $Receipt | Where-Object { $_ -match '^no-view-' }
    Get-LiveWeatherReasons $Log
}

<#
  Without its weather the sky is not the one a player sees. The other feeds are only told. A drive that records
  writes no 'missing' line when the weather service does not answer, so the log must say that the weather came.
  Nothing when there is no log to read (a packaged game).
#>
function Get-LiveWeatherReasons([string]$Log) {
    if (!$Log -or !(Test-Path -LiteralPath $Log)) { return }
    if ('weather' -in @(Get-MissingLiveAnswers $Log)) { 'live-weather-not-saved' }
    elseif (!(Select-String -LiteralPath $Log -Pattern 'LIVEANSWERS have weather ' -Quiet)) { 'live-weather-not-answered' }
}

<# The views a receipt does not have, and the ones over the limits that its reasons do not name yet. #>
function Get-PlayerViewReasons($Receipt) {
    foreach ($Name in $script:PlayerViews) {
        $V = @($Receipt.views | Where-Object { $_.name -eq $Name }) | Select-Object -First 1
        if (!$V) { "no-view-$Name"; continue }
        if ([int]$V.timed_frames -ge 100 -and [double]$V.frame_p95_ms -gt $script:MaxFrameP95Ms -and $Receipt.reasons -notmatch "slow-frames-$Name-p95-") { "slow-frames-$Name-p95-$($V.frame_p95_ms)ms" }
    }
}

<# The live feeds a drive had no saved answer for (its LIVEANSWERS lines). #>
function Get-MissingLiveAnswers([string]$Log) {
    if (!$Log -or !(Test-Path -LiteralPath $Log)) { return @() }
    return @(Select-String -LiteralPath $Log -Pattern 'LIVEANSWERS missing (\S+) at' | ForEach-Object { $_.Matches[0].Groups[1].Value } | Sort-Object -Unique)
}

<# One line with each view's speed, or nothing for a drive from one view. #>
function Get-PlayerViewText($Receipt) {
    if (!$Receipt -or !$Receipt.views) { return '' }
    return (@($Receipt.views | ForEach-Object { "$($_.name) $($_.frame_p95_ms) ms / $($_.hitches_over_100ms)" }) -join ', ')
}

<# Close-ups from each review frame's sidecar boxes, into review\crops. #>
function New-ReviewCrops {
    param([string]$RunDir, [string]$Ffmpeg = (Find-Ffmpeg))
    $Shots = Join-Path $RunDir 'review'
    if (-not $Ffmpeg -or -not (Test-Path $Shots)) { return 0 }
    $Crops = Join-Path $Shots 'crops'
    New-Item -ItemType Directory -Force $Crops | Out-Null
    $Count = 0
    foreach ($J in (Get-ChildItem $Shots -Filter '*.json')) {
        $Png = [IO.Path]::ChangeExtension($J.FullName, 'png')
        if (-not (Test-Path $Png)) { continue }
        $S = Get-Content $J.FullName -Raw | ConvertFrom-Json
        foreach ($P in $S.boxes.PSObject.Properties) {
            $B = $P.Value
            if (-not $B -or $B.Count -ne 4) { continue }
            $W = [int]($B[2] - $B[0]); $H = [int]($B[3] - $B[1])
            if ($W -lt 16 -or $H -lt 16) { continue }
            # Twice the size: a needle or a mirror is small in a 1280x720 frame.
            & $Ffmpeg -hide_banner -loglevel error -y -i $Png -vf "crop=${W}:${H}:$([int]$B[0]):$([int]$B[1]),scale=$($W * 2):-1" (Join-Path $Crops "$($J.BaseName)-$($P.Name).png")
            $Count++
        }
    }
    return $Count
}

<#
  The gauges of review.json, each dial over its own samples: the tachometer is read only at a steady engine
  speed (issue #275), so it can have far fewer than the speedometer. @{ Verdict; Speed; Rpm; Text }, each
  PASS, FAIL, TODO (too few samples, or no live speedometer needle) or N/A (the game says the car has no such
  dial, has_rpm_dial false: a 1965 Mustang has no tachometer), which is left out of the Verdict. Older receipts
  have no count per dial.
#>
function Get-GaugeVerdict($G) {
    $Count = { param($Name) if ($G.PSObject.Properties[$Name]) { [int]$G.$Name } else { [int]$G.samples } }
    $Lacks = { param($Name) $G.PSObject.Properties[$Name] -and -not $G.$Name }
    $Judge = {
        param([int]$Wrong, [int]$Of)
        if ($Of -lt $script:MinGaugeSamples) { 'TODO' } elseif ($Wrong -gt $script:MaxGaugeWrongShare * $Of) { 'FAIL' } else { 'PASS' }
    }
    $SpeedOf = & $Count 'speed_samples'; $RpmOf = & $Count 'rpm_samples'
    $Speed = if (& $Lacks 'has_speed_dial') { 'N/A' } elseif ($G.speed_unit -eq 'none') { 'TODO' } else { & $Judge ([int]$G.speed_wrong_samples) $SpeedOf }
    $Rpm = if (& $Lacks 'has_rpm_dial') { 'N/A' } else { & $Judge ([int]$G.rpm_wrong_samples) $RpmOf }
    $Verdict = if ('FAIL' -in $Speed, $Rpm) { 'FAIL' } elseif ('PASS' -notin $Speed, $Rpm -or 'TODO' -in $Speed, $Rpm) { 'TODO' } else { 'PASS' }
    $Spin = if ($G.PSObject.Properties['wheelspin_samples']) { ", wheelspin in $($G.wheelspin_samples)" } else { '' }
    $SpeedText = if ($Speed -eq 'N/A') { 'no speedometer in this car (N/A)' } else { "speed wrong in $([int]$G.speed_wrong_samples) of $SpeedOf samples ($Speed)" }
    $RpmText = if ($Rpm -eq 'N/A') { 'no tachometer in this car (N/A)' } else { "rpm wrong in $([int]$G.rpm_wrong_samples) of $RpmOf ($Rpm)" }
    return @{ Verdict = $Verdict; Speed = $Speed; Rpm = $Rpm
        Text = "$SpeedText, $RpmText; $([int]$G.samples) samples at a steady road speed$Spin; a dial needs $script:MinGaugeSamples samples" }
}

<#
  review.md for one launch. -Kind: preflight, launch, viewcheck or robot. -Result and -Reasons: what
  the game's own checks said. The numbers decide the launch, gauges and audio items when they can;
  every other item starts as TODO for the reviewer.
#>
function Write-ReviewSheet {
    param([string]$RunDir, [string]$Kind, [string]$Title, [string]$Result, [string]$Reasons, [hashtable]$Evidence)
    $Review = $null
    $ReviewJson = Join-Path $RunDir 'review.json'
    if (Test-Path $ReviewJson) { $Review = Get-Content $ReviewJson -Raw | ConvertFrom-Json }
    $Pre = $null
    $PreJson = Join-Path $RunDir 'preflight.json'
    if (Test-Path $PreJson) { $Pre = Get-Content $PreJson -Raw | ConvertFrom-Json }
    $Log = Join-Path $RunDir 'game.log'
    $Shots = @(Get-ChildItem (Join-Path $RunDir 'review') -Filter '*.png' -ErrorAction SilentlyContinue | Sort-Object Name)
    $Auto = @{}
    $Note = @{}

    # Launch: a crash, a hang or no result line fails it.
    if ($Evidence.Crashed) { $Auto.launch = 'FAIL'; $Note.launch = "crash: $($Evidence.CrashDirs -join ', ')" }
    elseif ($Evidence.Hung) { $Auto.launch = 'FAIL'; $Note.launch = 'the game did not quit in time and was stopped' }
    elseif (-not $Result) { $Auto.launch = 'FAIL'; $Note.launch = 'no result line in the log' }
    else { $Auto.launch = 'PASS'; $Note.launch = "result $Result" }

    # Gauges from the sidecars: the needles against the true values while the speed is steady.
    if ($Review -and $Review.gauges.samples -gt 0) {
        $G = $Review.gauges
        $Dials = Get-GaugeVerdict $G
        $Auto.gauges = $Dials.Verdict
        $Note.gauges = "speed ($($G.speed_unit)) median error $($G.speed_median_error), p95 $($G.speed_p95_error); rpm median error $($G.rpm_median_error), p95 $($G.rpm_p95_error); $($Dials.Text)$(if ($G.speed_unit -eq 'none' -and $Dials.Speed -ne 'N/A') { '; no live speedometer needle: read the cluster crops' })"
    }
    if ($Review) {
        $St = $Review.steering
        $Note.steering = "MEASURED rim $($St.rim_deg_per_road_wheel_deg) deg per road-wheel deg (car data $($St.car_data_ratio)); lock to lock $($St.lock_to_lock_turns) turns (car data $($St.car_data_lock_to_lock_turns)); fastest rim $($St.max_rim_speed_dps) deg/s. Direction and smoothness: look at the wheel crops."
    }

    # The cockpit steer test (-OsdsCockpitTest): gauges fixed, the wheel on its column.
    $CockpitJson = Join-Path $RunDir 'cockpit\cockpit.json'
    if (Test-Path $CockpitJson) {
        $Ck = Get-Content $CockpitJson -Raw | ConvertFrom-Json
        $R = [string]$Ck.reasons
        $GaugeBad = $R -match 'gauge|cluster-pixels|holds-other-parts|dash-move'
        $ColumnBad = $R -match 'off-its-column|hub-moves|rim-tilted|wrong-way|rim-at-full-lock'
        $Auto.cockpit = if ($GaugeBad) { 'FAIL' } else { 'PASS' }
        $Note.cockpit = "cockpit test: gauges and dash move $($Ck.gauges_max_move_cm) cm / $($Ck.gauges_max_turn_deg) deg (limit $($Ck.limits.fixed_move_cm) cm / $($Ck.limits.fixed_turn_deg) deg, worst $($Ck.gauges_worst)); needles turned at rest $($Ck.needle_max_turn_at_rest_deg) deg ($($Ck.needle_worst)); cluster pixels changed $($Ck.cluster_changed_percent) % with the wheel hidden (limit $($Ck.limits.cluster_changed_percent) %); wheel mesh vertices outside the rim $($Ck.outside_rim_percent) %. Frames cockpit\centre.png, full-left.png, full-right.png, *-nowheel.png, diff-full-left.png, diff-full-right.png"
        $Auto.column = if ($ColumnBad) { 'FAIL' } else { 'PASS' }
        $Note.column = "cockpit test: off-axis turn $($Ck.wheel_off_axis_deg) deg (limit $($Ck.limits.wheel_off_axis_deg)), hub moves $($Ck.hub_move_cm) cm (limit $($Ck.limits.hub_move_cm)), rim tilt $($Ck.rim_tilt_deg) deg on the column (limit $($Ck.limits.rim_tilt_deg); -1: no vertices), full lock $($Ck.rim_full_lock_left_deg) / $($Ck.rim_full_lock_right_deg) deg against $($Ck.expected_full_lock_deg) deg, ratio $($Ck.ratio) (car data $($Ck.car_data_ratio)), lock to lock $($Ck.lock_to_lock_turns) turns"
    }

    # A random place: frame times, the load and the start decide their items.
    if ($Kind -eq 'random' -and $Pre) {
        $Auto.frames = if ([double]$Pre.frame_p95_ms -gt $script:MaxFrameP95Ms -or [int]$Pre.hitches_over_100ms -gt $script:MaxHitches) { 'FAIL' } else { 'PASS' }
        $Note.frames = "frame p95 $($Pre.frame_p95_ms) ms (limit $script:MaxFrameP95Ms), hitches over 100 ms $($Pre.hitches_over_100ms) (limit $script:MaxHitches)$(if ($Times = Get-HitchTimeText $Pre) { ": $Times" })"
        $Auto.start = if ($Pre.fell_back) { 'FAIL' } else { 'PASS' }
        $Note.start = "place " + $Pre.place + ", fell back " + $Pre.fell_back
    }
    if ($Kind -eq 'random' -and (Test-Path $Log)) {
        $PlacedLine = Select-String -Path $Log -Pattern 'Car placed.*after ([\d.]+) s' | Select-Object -First 1
        if ($PlacedLine) {
            $LoadS = [double]$PlacedLine.Matches[0].Groups[1].Value
            $Auto.load = if ($LoadS -gt 60) { 'FAIL' } else { 'PASS' }
            $Note.load = "car placed $LoadS s after the start (limit 60 s)"
        } else { $Auto.load = 'FAIL'; $Note.load = 'the car was never placed' }
    }

    # Audio: errors and warnings the audio code logged.
    if (Test-Path $Log) {
        $Audio = @(Select-String -Path $Log -Pattern '(LogAudio\w*|LogOsdsAudio\w*|LogOsdsEngineSound\w*): (Error|Warning)')
        $Auto.audio = if ($Audio.Count -eq 0) { 'PASS' } else { 'FAIL' }
        $Note.audio = if ($Audio.Count -eq 0) { 'no audio errors or warnings in game.log' } else { "$($Audio.Count) lines, first: $(($Audio[0].Line -replace '^\[.*?\]\[.*?\]', '').Trim())" }
    } else { $Auto.audio = 'FAIL'; $Note.audio = 'no game log' }

    if ($Pre) {
        $Note.popin = "pre-flight: tile pop-in $($Pre.tile_popins), car pop-in $($Pre.car_popins), flash frames $($Pre.flash_frames)"
        $Note.road = "pre-flight: steps $($Pre.road_steps) (max $($Pre.max_step_cm) cm), gaps $($Pre.road_gaps), jolts at tile borders $($Pre.border_jolts)"
        $Note.sky = "pre-flight: white sky $($Pre.sky_white_percent) % of sky samples"
        $Note.traffic = "pre-flight: stuck traffic $($Pre.stuck_traffic)"
        $Note.place = "place `"$($Pre.place)`"; view check $(if ($Pre.viewcheck_ran) { if ($Pre.viewcheck_passed) { 'PASS' } else { "FAIL ($($Pre.viewcheck_reasons))" } } else { 'not run' }); fell back $($Pre.fell_back)"
    }

    $Q = [string][char]96
    $ResultText = if ($Result) { $Result } else { 'none' }
    $ReasonText = if ($Reasons -and $Reasons -ne 'ok') { " ($Reasons)" } else { '' }
    $CrashText = if ($Evidence.CrashDirs.Count) { "; crash: ${Q}crash\${Q}" } else { '' }
    $VideoText = if (Test-Path (Join-Path $RunDir 'video.mp4')) { ", video ${Q}video.mp4${Q}, contact sheet ${Q}sheet.png${Q}" } else { '' }
    $Lines = @("# Review: $Title", '',
        "Kind: $Kind. Game result: **$ResultText**$ReasonText.",
        "Run folder: ${Q}$RunDir${Q}. Command line: ${Q}cmdline.txt${Q}; commit and exit code: ${Q}run.txt${Q}; GPU: ${Q}gpu.txt${Q}; log: ${Q}game.log${Q}$CrashText.",
        "Frames: $($Shots.Count) full-size in ${Q}review\${Q} (start, every 5 s, events), close-ups in ${Q}review\crops\${Q}$VideoText.", '')
    if ($Review) {
        $Lines += @('## Measured', '',
            "- Steering wheel: **$($Review.steering.rim_deg_per_road_wheel_deg) rim degrees per road-wheel degree** (car data $($Review.steering.car_data_ratio)); **lock to lock $($Review.steering.lock_to_lock_turns) turns** (car data $($Review.steering.car_data_lock_to_lock_turns)) at a road-wheel full lock of $($Review.steering.full_lock_road_wheel_deg) deg; fastest rim motion $($Review.steering.max_rim_speed_dps) deg/s; largest rim angle $($Review.steering.max_rim_deg) deg.",
            "- Gauges: $($Note.gauges)",
            "- Events: $(if ($Review.events.Count) { ($Review.events | Select-Object -First 30) -join '; ' } else { 'none' })", '')
    }
    $Lines += @('## Verdicts', '',
        'Look at every frame in `review\` and the crops before you write a verdict. Each verdict is PASS, FAIL or N/A; give the frame for each FAIL. TODO means not reviewed yet.', '',
        '| Item | Verdict | Evidence (frames, numbers) |', '|---|---|---|')
    $Items = if ($Kind -eq 'random') { $script:ReviewItems + $script:RandomItems } else { $script:ReviewItems }
    foreach ($I in $Items) {
        $V = if ($Auto.ContainsKey($I.Key)) { $Auto[$I.Key] } else { 'TODO' }
        $E = if ($Note.ContainsKey($I.Key)) { $Note[$I.Key] } else { '' }
        $Lines += "| $($I.Name) | $V | $($E -replace '\|', '/') |"
    }
    $Lines += @('', '## Reviewer', '', 'Reviewed by: TODO', '', 'Notes: ')
    $Lines | Set-Content -Encoding utf8 (Join-Path $RunDir 'review.md')
}

<# @{ Complete; Todo (items); Failed (items) } for one review.md. #>
function Test-ReviewSheet([string]$Path) {
    $Todo = @(); $Failed = @(); $Seen = 0
    foreach ($Line in (Get-Content $Path)) {
        if ($Line -match '^\| (.+?) \| (\S+) \|') {
            $Item = $Matches[1]; $V = $Matches[2]
            if ($Item -eq 'Item' -or $Item -match '^-+$') { continue }
            $Seen++
            if ($V -notin @('PASS', 'FAIL', 'N/A')) { $Todo += $Item }
            elseif ($V -eq 'FAIL') { $Failed += $Item }
        }
        elseif ($Line -match '^Reviewed by: TODO') { $Todo += 'Reviewed by' }
    }
    if ($Seen -lt $script:ReviewItems.Count) { $Todo += "only $Seen of $($script:ReviewItems.Count) items" }
    return @{ Complete = ($Todo.Count -eq 0); Todo = $Todo; Failed = $Failed }
}

<#
  The screen's own resolution (the largest display that Windows reports), as '-ResX=W', '-ResY=H'.
  Picture and driving tests run at this resolution: a smaller window is not what the player sees,
  and its result is NOT VALID FOR SIGN-OFF. 1920x1080 when Windows reports nothing.
#>
function Get-NativeResolution {
    $Best = @(Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | Where-Object { $_.CurrentHorizontalResolution } |
        Sort-Object { [int]$_.CurrentHorizontalResolution * [int]$_.CurrentVerticalResolution } -Descending)
    if ($Best.Count) { $W = $Best[0].CurrentHorizontalResolution; $H = $Best[0].CurrentVerticalResolution; return @("-ResX=$W", "-ResY=$H", "-OsdsNativeRes=${W}x$H") }
    return @('-ResX=1920', '-ResY=1080', '-OsdsNativeRes=1920x1080')
}

<#
  The window size of a picture or driving test, as game arguments. -Size is 'WxH' (default 1920x1080, the size the
  High preset's 45 fps target was tuned for) or 'native' (the screen's own size, for a sign-off run).
  -OsdsNativeRes always names the screen, so the review still marks a smaller window "below-native-resolution"
  (NOT VALID FOR SIGN-OFF); -OsdsWindowRes asks a visible run (-ShowWindow) for a window of that size
  instead of the borderless screen-sized one.
#>
function Get-TestResolution {
    param([string]$Size = '1920x1080')
    $Native = @(Get-NativeResolution)
    if ($Size -eq 'native') { return $Native }
    if ($Size -notmatch '^(\d{3,5})x(\d{3,5})$') { throw "Resolution '$Size' is not 'native' or WxH (for example 1920x1080)." }
    # Unreal otherwise substitutes a smaller viewport when the requested size exceeds the display.
    return @("-ResX=$($Matches[1])", "-ResY=$($Matches[2])", $Native[2], "-OsdsWindowRes=$($Matches[1])x$($Matches[2])", '-ForceRes')
}
