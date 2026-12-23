<#
.SYNOPSIS
  The pre-flight check: the robot drives every hero road with every hero car, records a
  video of each drive and fails the build on what a player would see.

.DESCRIPTION
  For each road and car it starts the game (editor binaries, -game, Ultra graphics,
  1920x1080 (-Resolution native for the screen's own size), the one-editor lock of scripts\EditorLock.ps1, a fixed midday time) with
  -OsdsViewCheck -OsdsPreflight. AOsdsPreflight waits for the VIEWCHECK line,
  drives the road for -Seconds through the real input stack, records the view at 10 frames
  a second and writes one line:

    PREFLIGHT PASS|FAIL road=.. car=.. ... reasons=..

  and a preflight.json. Native Ultra sign-off also drives every route with the shipped graphics
  settings and without recording. That drive judges frame pacing and keeps its receipt and
  effective settings in the timing subfolder. This script encodes the frames to <road>-<car>.mp4 with ffmpeg, makes
  a 4 x 3 contact sheet <road>-<car>-sheet.png, and writes report.md with a table and links,
  all in Saved\Preflight\<date-time>\. A missing PREFLIGHT line, a timeout or an engine error
  fails the run. So do a 95th percentile frame time over 33.3 ms, any frame over 100 ms from
  the moment the player can drive, and a missing photo scan (data\art\cc0). gpu-power.json in each
  drive's folder holds the enforced GPU power limit at the start and the end; a capped run is
  marked "not comparable" in the report. The report also has the highest video memory of each drive and warns
  when it is over the budget (6.7 GB on Ultra, 5.8 on High; scripts\GpuPower.ps1). The warning fails nothing.
  Each finished pre-flight adds one row (commit, result, report) to the PC-wide index %LOCALAPPDATA%\OSDS\preflight-index.csv, which scripts\playtest.ps1 reads.

  Roads (scripts\preflight.ps1 -Roads ...):
    ocean-drive  Ocean Drive, Miami Beach (the bundled start, offline)
    dragon       US 129 Tail of the Dragon at Deals Gap, TN
    nebraska     Princeton Road gravel, Lancaster County, NE
    big-sur      CA-1 Cabrillo Highway, Big Sur, south of Bixby Bridge
    and, on request only, ten places across the US for the world-detail checks: mojave,
    colorado-pass, kansas-plains, maine-forest, oregon-coast, atlanta-suburb, iowa-town,
    chicago, minnesota-north, south-texas (the car starts on the nearest road).
  The default cars are the three Drivable road cars: nb2001_lowered (Miata), mini15s (Mini)
  and porsche992 (Porsche 911).
  The roads other than Ocean Drive need the map helper (tools\atlas.exe) and the network.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\preflight.ps1
  powershell -ExecutionPolicy Bypass -File scripts\preflight.ps1 -Roads ocean-drive -Cars nb2001_lowered -Seconds 20
  powershell -ExecutionPolicy Bypass -File scripts\preflight.ps1 -Roads random -Cars nb2001_lowered -PlayerMode
#>
param(
    # Show the game's window (default: off screen, -RenderOffScreen, nothing on the desktop).
    [switch]$ShowWindow,
    [string[]]$Roads = @('ocean-drive', 'dragon', 'nebraska', 'big-sur'),
    [string[]]$Cars = @('nb2001_lowered', 'mini15s', 'porsche992'),
    [int]$Seconds = 60,
    [string]$Utc = '2026-11-12T17:00:00Z',
    [string]$EngineDir = $(if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.8' }),
    [int]$TimeoutMinutes = 20,
    [int]$LockTimeoutMinutes = 120,
    [switch]$KeepFrames,
    # A keen driver on an empty road: no speed limit, 75 % of the car's skidpad grip, traffic off.
    [switch]$Keen,
    # The negative test: at speed the robot yanks the stick with the handbrake on. Every run must
    # FAIL with a spin; the script exits 0 when they do, and writes no row to the index.
    [switch]$ForceSpin,
    # The seed for 'random' and 'pool' (default: today's date as yyyyMMdd).
    [int]$Seed = -1,
    # How many places 'random' draws from data\test-places.json.
    [int]$RandomCount = 3,
    # More game arguments for every run, for A/B tests (for example -ExtraArgs -DPCVars=osds.Reflex=1).
    # It takes every argument the script does not know, so a value that starts with '-' binds
    # (a single [string] refused one: "Missing an argument for parameter 'ExtraArgs'").
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$ExtraArgs = @(),
    # The graphics preset of every run (ultra by default; high for the second fps number).
    [ValidateSet('low', 'medium', 'high', 'ultra')][string]$Graphics = 'ultra',
    # The window size: 'WxH' (default 1920x1080, what the High preset's 45 fps target is tuned for) or
    # 'native' for the screen's own size (a sign-off run). Issue #69: native 3440x1440 ran at about 10 fps.
    [string]$Resolution = '1920x1080',
    # Run even when Source\ is newer than the built binary (a deliberate A/B on old bits).
    [switch]$AllowStaleBinary,
    # Show what players see (issue #285): the place's live answers (saved once, then replayed), the sharpened ground, and
    # the far, high and seat views. Each drive runs again without recording to time each view.
    [switch]$PlayerMode,
    # The saved live answers to use; a new name saves new ones.
    [string]$LiveSet = 'default',
    # Run the same drives in a staged Development package with game logs enabled.
    [string]$GameExe = ''
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
. (Join-Path $PSScriptRoot 'ReviewLib.ps1')
. (Join-Path $PSScriptRoot 'GpuPower.ps1')
. (Join-Path $PSScriptRoot 'ScreenInfo.ps1')
. (Join-Path $PSScriptRoot 'ShippedScans.ps1')
$Root = Split-Path -Parent $PSScriptRoot
$Project = Join-Path $Root 'OSDS.uproject'
$Editor = Join-Path $EngineDir 'Engine\Binaries\Win64\UnrealEditor.exe'
if ($GameExe) {
    if (!(Test-Path -LiteralPath $GameExe -PathType Leaf)) { Write-Host "No packaged game at $GameExe."; exit 2 }
    $Exe = (Resolve-Path -LiteralPath $GameExe).Path
    $LaunchArgs = @()
    $GameBinary = Join-Path (Split-Path -Parent $Exe) 'OSDS\Binaries\Win64\OSDS.exe'
    if (!(Test-Path -LiteralPath $GameBinary)) { $GameBinary = $Exe }
} else {
    if (-not (Test-Path $Editor)) { Write-Host "No Unreal Editor at $Editor (set -EngineDir or UE_ROOT)."; exit 2 }
    $Exe = $Editor
    $LaunchArgs = @(('"{0}"' -f $Project), '-game', '-log')
    $GameBinary = '' # each module's own library (Get-StaleBinary)
}
$Ffmpeg = (Get-Command ffmpeg -ErrorAction SilentlyContinue).Source
if (-not $Ffmpeg) {
    $Found = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter ffmpeg.exe -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($Found) { $Ffmpeg = $Found.FullName }
}
if (-not $Ffmpeg) { Write-Host 'No ffmpeg: install it once with "winget install Gyan.FFmpeg" (free), then run again.'; exit 2 }

# Never drive a binary older than the code: a refused or failed build (disk guard, build error) leaves the
# old one, and its numbers describe the wrong game (issue #142). -AllowStaleBinary is for a deliberate A/B on old bits.
$Stale = Get-StaleBinary -Root $Root -Binary $GameBinary
if ($Stale.Stale) {
    if ($AllowStaleBinary) { Write-Host "WARNING: running on a stale binary (-AllowStaleBinary): $($Stale.Reason)" }
    else {
        Write-Host "PREFLIGHT REFUSED: the game binary is older than the source: $($Stale.Reason)."
        Write-Host 'Build first (scripts\check.ps1 -Tier fast; free disk space if it refused for space), then run again.'
        exit 3
    }
}

# Without the photo scans the walls and the lawn are not the product, and every release drive of 4.3 ran that way (issue #264).
# The game itself also fails such a drive (missing-scans-N); this stops before the first launch. The spin test needs no picture.
$ScanRoot = if ($GameExe) { Join-Path (Split-Path -Parent $Exe) 'OSDS' } else { $Root }
if ($GameExe -and !(Test-Path -LiteralPath (Join-Path $ScanRoot 'data'))) { $ScanRoot = [IO.Path]::GetFullPath((Join-Path (Split-Path -Parent $Exe) '..\..')) }
$NoScans = @(Get-MissingScans $ScanRoot)
if ($NoScans.Count -and -not $ForceSpin) {
    Write-Host "PREFLIGHT REFUSED: no drive was started. $($NoScans.Count) of $($script:ShippedScans.Count) photo scans are missing under $ScanRoot\data\art\cc0 (first: $($NoScans[0]))."
    Write-Host 'Run scripts\fetch-cc0.ps1 (the lawn scan needs -Resolution 2k -Only ambientcg:Grass004), then run again.'
    exit 3
}

# Each view needs 100 timed frames after the 5 s warm-up: at 30 frames a second the far view of a 25 s drive has 150.
if ($PlayerMode -and $Seconds -lt 25) { Write-Host 'With -PlayerMode a drive needs at least 25 seconds (-Seconds 25).'; exit 2 }

# "powershell -File" hands "a,b" over as one string.
$Roads = @($Roads | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$Cars = @($Cars | ForEach-Object { $_ -split ',' } | Where-Object { $_ })

$Defs = @{
    'ocean-drive' = @('-OsdsBundledStart')
    'dragon'      = @('-OsdsStart=35.4792763,-83.9327265', '"-OsdsStartRoad=Calderwood Highway"')
    'nebraska'    = @('-OsdsStart=40.56724,-96.5909', '"-OsdsStartRoad=Princeton Road"')
    'big-sur'     = @('-OsdsStart=36.363197,-121.900041', '"-OsdsStartRoad=Cabrillo Highway"')
    # Places across the US for the world-detail checks (docs/research/world-detail-v2-plan.md):
    # not in the default list; the car starts on the nearest road.
    'mojave'         = @('-OsdsStart=34.5583,-115.7442')   # National Trails Highway (Route 66), Amboy CA
    'colorado-pass'  = @('-OsdsStart=39.1087,-106.5642')   # CO-82, Independence Pass
    'kansas-plains'  = @('-OsdsStart=38.3634,-98.7648')    # near Great Bend KS
    'maine-forest'   = @('-OsdsStart=45.3417,-69.9706')    # US-201, The Forks ME
    'oregon-coast'   = @('-OsdsStart=45.8918,-123.9615')   # US-101, Cannon Beach OR
    'atlanta-suburb' = @('-OsdsStart=33.9526,-84.5499')    # Marietta GA
    'iowa-town'      = @('-OsdsStart=41.4080,-92.9163')    # Pella IA
    'chicago'        = @('-OsdsStart=41.8847,-87.6245')    # Michigan Avenue, the Loop
    'minnesota-north' = @('-OsdsStart=48.0519,-92.8310')   # US-53, Orr MN
    'south-texas'    = @('-OsdsStart=26.4815,-97.7831')    # US-77, Raymondville TX
    # The QA list of hard places (2.0.4): each stresses a different system.
    'lombard'        = @('-OsdsStart=37.8021,-122.4187')   # Lombard St, San Francisco: steep grade, road steps
    'million-dollar' = @('-OsdsStart=37.99,-107.66')       # US-550 near Ouray CO: switchbacks along cliffs
    'pikes-peak'     = @('-OsdsStart=38.8481613,-105.0533868') # Pikes Peak Highway (Photon), above the tree line: altitude, hairpins
    'badwater'       = @('-OsdsStart=36.23,-116.77')       # Badwater Road CA: ground below sea level
    'mackinac'       = @('-OsdsStart=45.817,-84.728')      # Mackinac Bridge MI: a long bridge over water
    'seven-mile'     = @('-OsdsStart=24.706,-81.154')      # Seven Mile Bridge FL: a low bridge
    'bay-bridge-tunnel' = @('-OsdsStart=37.03,-76.08')     # Chesapeake Bay Bridge-Tunnel VA
    'glenwood'       = @('-OsdsStart=39.555,-107.245')     # I-70 Glenwood Canyon: stacked carriageways
    'high-five'      = @('-OsdsStart=32.925,-96.764')      # High Five interchange, Dallas: levels
    'us-50-nevada'   = @('-OsdsStart=39.3,-117.0')         # US-50 Nevada: long straight at speed
    'jersey-sea'     = @('-OsdsStart=39.80421,-74.03156')  # In the Atlantic 5 km off New Jersey: the start must find the shore road
    # and track-<id> for every race track (below).
}
$HardPlaces = @('dragon', 'lombard', 'million-dollar', 'pikes-peak', 'badwater', 'mackinac', 'seven-mile', 'bay-bridge-tunnel', 'glenwood', 'high-five', 'us-50-nevada', 'nebraska', 'jersey-sea')
if ($Seed -lt 0) { $Seed = [int](Get-Date -Format 'yyyyMMdd') }
# Ordinary US places: the world must work everywhere, not only on the hero roads.
$PlacesFile = Join-Path $Root 'data\test-places.json'
$TestPlaces = @()
if (Test-Path $PlacesFile) { $TestPlaces = @((Get-Content $PlacesFile -Raw | ConvertFrom-Json)) }
# Each test place drives at its own local solar noon on the -Utc date (12 h - lon/15), so Anchorage
# and Hilo get daylight too; an explicit -Utc keeps one time for every run.
$PlaceUtc = @{}
$UtcGiven = $PSBoundParameters.ContainsKey('Utc')
$Day = ([datetime]::Parse($Utc, [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::AdjustToUniversal)).Date
foreach ($P in $TestPlaces) {
    $Defs[$P.key] = @("-OsdsStart=$($P.lat),$($P.lon)")
    $PlaceUtc[$P.key] = $Day.AddHours(12.0 - [double]$P.lon / 15.0).ToString('yyyy-MM-ddTHH:mm:ssZ')
}
# Race tracks (data\tracks\tracks.json): track-<id> starts on the track's start/finish line and the
# robot laps its racing surface (track-daytona, track-bristol, track-watkinsglen, ...).
$TracksFile = Join-Path $Root 'data\tracks\tracks.json'
if (Test-Path $TracksFile) {
    foreach ($T in @((Get-Content $TracksFile -Raw -Encoding utf8 | ConvertFrom-Json).tracks)) {
        if ($T.kind -eq 'street') { continue }
        $Defs["track-$($T.id)"] = @("-OsdsTrack=$($T.id)")
        $PlaceUtc["track-$($T.id)"] = $Day.AddHours(12.0 - [double]$T.start[1] / 15.0).ToString('yyyy-MM-ddTHH:mm:ssZ')
    }
}
$Defs['pool'] = @('-OsdsRandomStart', "-OsdsStartSeed=$Seed")
$Expanded = @()
foreach ($Road in $Roads) {
    if ($Road -eq 'random') {
        if (-not $TestPlaces.Count) { Write-Host "No places in $PlacesFile"; exit 2 }
        # A seeded System.Random partial shuffle: the same draw in Windows PowerShell 5.1 and PowerShell 7.
        $Rng = [System.Random]::new($Seed)
        $Keys = @($TestPlaces | ForEach-Object { $_.key })
        $Take = [Math]::Max(1, [Math]::Min($RandomCount, $Keys.Count))
        for ($i = 0; $i -lt $Take; $i++) { $j = $Rng.Next($i, $Keys.Count); $t = $Keys[$i]; $Keys[$i] = $Keys[$j]; $Keys[$j] = $t }
        $Draw = @($TestPlaces | Where-Object { $Keys[0..($Take - 1)] -contains $_.key })
        Write-Host "Random places (seed $Seed): $(($Draw | ForEach-Object { $_.key }) -join ', ')"
        $Expanded += @($Draw | ForEach-Object { $_.key })
    } elseif ($Road -eq 'randomus') {
        # Fresh random points across the US by place type (scripts\RandomPlaces.ps1 areas), not the fixed list.
        . (Join-Path $PSScriptRoot 'RandomPlaces.ps1')
        foreach ($P in @(Get-RandomUSPlaces -Count $RandomCount -Seed $Seed -Root $Root -AreasOnly)) {
            $Key = "rand-$($P.Type)-$($P.Index)"
            $Defs[$Key] = @("-OsdsStart=$($P.Lat),$($P.Lon)")
            $PlaceUtc[$Key] = $Day.AddHours(12.0 - [double]$P.Lon / 15.0).ToString('yyyy-MM-ddTHH:mm:ssZ')
            Write-Host "Random US place $Key at $($P.Lat),$($P.Lon)"
            $Expanded += $Key
        }
    } elseif ($Road -eq 'hard') { $Expanded += $HardPlaces
    } else { $Expanded += $Road }
}
$Roads = $Expanded
$CarNames = @{ 'nb2001_lowered' = 'Miata'; 'mustang65' = 'Mustang'; 'mini15s' = 'Mini'; 'porsche992' = 'Porsche 911'; 'carboncoupe' = 'Carbon Coupe' }

# A game run needs no platform SDK check: skip the start-up call to Unreal Build Tool,
# which waits while another checkout builds.
$env:UE_SKIP_UBT_SDK_SETUP = '1'
$Commit = (& git -C $Root rev-parse --short HEAD).Trim()
if (& git -C $Root status --porcelain --untracked-files=no -- Source Config Content) { $Commit += '-dirty' }
$Stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
# Every launch keeps its evidence for a review (scripts\ReviewLib.ps1): one folder for the whole pre-flight.
$RunDir = Join-Path $Root "Saved\Review\$Stamp-$($Commit -replace '-dirty', 'd')-preflight"
New-Item -ItemType Directory -Force $RunDir | Out-Null
Write-Host "Pre-flight of $Commit -> $RunDir"

$Rows = @()
$Paired = $Graphics -eq 'ultra' -and $Resolution -eq 'native' -and !$ForceSpin
$WindowArgs = if ($ShowWindow -and $Resolution -ne 'native') { @('-Windowed') } else { @(Get-TestWindowArgs $ShowWindow) }

function Invoke-PreflightDrive {
    param([string]$Name, [string]$Road, [string]$Out, [string[]]$GameArguments)
    New-Item -ItemType Directory -Force $Out | Out-Null
    $Log = Join-Path $Out 'game.log'
    $GameArguments += @(('"-OsdsPreflightOut={0}"' -f $Out), ('"-abslog={0}"' -f $Log))
    # The game mutes itself while its window is not in front (UnfocusedVolumeMultiplier 0 by default),
    # and a test window is rarely in front, so audio.wav came out silent. A later -ini in ExtraArgs wins.
    $GameArguments += '-ini:Engine:[Audio]:UnfocusedVolumeMultiplier=1.0'
    # Every drive's frame times are reported: none may wait for the screen (an own value in ExtraArgs still wins).
    $GameArguments += $TimedDriveArgs
    if ($ExtraArgs) { $GameArguments += @($ExtraArgs) }
    if (-not (Enter-EditorLock -GpuTest -TimeoutMinutes $LockTimeoutMinutes -Why "pre-flight $Name on $Root")) { exit 1 }
    $TimedOut = $false
    $Started = Get-Date
    $ExitCode = -1
    $ScreenBefore = Get-ScreenInfo
    $PowerLog = Start-GpuPowerLog $Out
    try {
        Write-Host "Pre-flight: $Name"
        $P = Start-Process -FilePath $Exe -ArgumentList ($GameArguments -join ' ') -PassThru
        if (-not $P.WaitForExit($TimeoutMinutes * 60 * 1000)) {
            Stop-ProcessTree -ProcessId $P.Id
            $TimedOut = $true
        } else { $ExitCode = $P.ExitCode }
    }
    finally { $Power = Stop-GpuPowerLog $PowerLog; Exit-EditorLock }
    Write-Host "  $(Get-GpuPowerText $Power)"
    Write-Host "  $((Get-GpuMemoryVerdict $Power $Graphics).text)"
    $CommandLine = ('"{0}" {1}' -f $Exe, ($GameArguments -join ' '))
    $Evidence = Save-ReviewEvidence -RunDir $Out -Root $Root -Log $Log -CommandLine $CommandLine -Started $Started -TimedOut $TimedOut -ExitCode $ExitCode
    $Line = if (Test-Path $Log) { Select-String -LiteralPath $Log -Pattern 'PREFLIGHT (PASS|FAIL) .*' | Select-Object -Last 1 }
    $ViewLine = if (Test-Path $Log) { Select-String -LiteralPath $Log -Pattern 'VIEWCHECK (PASS|FAIL)' | Select-Object -Last 1 }
    $Engine = @(if (Test-Path $Log) { Select-String -LiteralPath $Log -Pattern 'Ensure condition failed|Fatal error|LogOSDS\w*: Error:' })
    $MaterialFallback = @(if (Test-Path $Log) { Select-String -LiteralPath $Log -Pattern 'Failed to compile Material .*M_OSDS.*Default Material will be used' })
    $Stats = Get-ReviewPreflightReceipt (Join-Path $Out 'preflight.json') $Road $Started -AllowEmptyTiming:$ForceSpin
    $Screen = Save-ScreenVerdict $Out $ScreenBefore $Stats
    Write-Host "  $(Get-ScreenText $Screen)"
    $Failures = @(
        if ($TimedOut) { "timed out after $TimeoutMinutes min" }
        elseif ($ExitCode -ne 0) { "exit-$ExitCode" }
        if ($Evidence.Crashed) { 'crash (see crash folder)' }
        if ($Engine.Count) { "$($Engine.Count) engine errors" }
        if ($MaterialFallback.Count) { "$($MaterialFallback.Count) OSDS materials fell back (see game.log)" }
        if (!$Line) { 'no PREFLIGHT line' }
        if (!$Stats) { 'no fresh pre-flight receipt' }
    )
    [pscustomobject]@{ Evidence = $Evidence; Line = $Line; View = $ViewLine; Stats = $Stats; Failures = $Failures; Power = $Power; Screen = $Screen }
}

foreach ($Road in $Roads) {
    if (-not $Defs.ContainsKey($Road)) { Write-Host "Unknown road $Road"; $Rows += [pscustomobject]@{ Road = $Road; Car = '-'; Result = 'FAIL'; Reasons = 'unknown road' }; continue }
    foreach ($Car in $Cars) {
        $Name = "$Road-$Car"
        $Out = Join-Path $RunDir $Name
        $Args = $LaunchArgs + @('-OsdsWorld') + @(if (-not $PlayerMode) { '-OsdsNoLive', '-OsdsNoNeural' }) + @("-OsdsGraphics=$Graphics",
            "-OsdsUtc=$(if (-not $UtcGiven -and $PlaceUtc.ContainsKey($Road)) { $PlaceUtc[$Road] } else { $Utc })",
            "-OsdsCar=$Car", '-OsdsPreflight', "-OsdsPreflightRoad=$Road", "-OsdsPreflightSeconds=$Seconds",
            '-NoLiveCoding', '-nosplash', '-unattended') + @($WindowArgs) + @(Get-TestResolution $Resolution) + $Defs[$Road] +
            @(if ($Keen) { '-OsdsPreflightKeen' }) + @(if ($ForceSpin) { '-OsdsPreflightForceSpin' })
        $VisualArgs = $Args + @('-OsdsViewCheck', '-OsdsReview') + @(if ($ShowWindow) { '-OsdsAsyncPreflight' }) + @(if ($PlayerMode) { Get-PlayerModeArgs -Record -Set $LiveSet })
        $Visual = Invoke-PreflightDrive -Name $Name -Road $Road -Out $Out -GameArguments $VisualArgs
        $Line = $Visual.Line
        $Stats = $Visual.Stats
        $Reasons = @($Visual.Failures)
        $Timing = $null
        if ($Paired -or $PlayerMode) {
            $TimingDir = Join-Path $Out 'timing'
            $TimingArgs = $Args + @('-OsdsPreflightNoFrames', '-OsdsTimingEvidence') + @(if ($PlayerMode) { Get-PlayerModeArgs -Set $LiveSet })
            $Timing = Invoke-PreflightDrive -Name "$Name (gameplay timing)" -Road $Road -Out $TimingDir -GameArguments $TimingArgs
            $Reasons += @($Timing.Failures | ForEach-Object { "timing $_" })
            if ($Paired) {
                $Pair = @{
                    Visual = $Stats; Timing = $Timing.Stats; Road = $Road; Car = $Car
                    VisualSettings = (Read-ReviewJson (Join-Path $Out 'review.json')).settings
                    TimingSettings = Read-ReviewJson (Join-Path $TimingDir 'settings.json')
                }
                $Reasons += @(Get-PairedPreflightReasons @Pair)
            }
            if ($PlayerMode) {
                $TimingLog = Join-Path $TimingDir 'game.log'
                $Reasons += @(Get-PlayerDriveReasons -Visual $Stats -Timing $Timing.Stats -TimingLog $TimingLog -VisualLog (Join-Path $Out 'game.log') | Where-Object { $_ -notin $Reasons })
                Write-Host "  Views (p95 / over 100 ms): $(Get-PlayerViewText $Timing.Stats)"
                $NoAnswer = @(Get-MissingLiveAnswers $TimingLog)
                if ($NoAnswer.Count) { Write-Host "  No saved live answer for: $($NoAnswer -join ', ')" }
            }
        }
        elseif ($Stats) {
            if ($Line -and $Line.Matches[0].Groups[1].Value -ne 'PASS') {
                $Reasons += $(if ($Stats.reasons -and $Stats.reasons -ne 'ok') { $Stats.reasons } else { 'preflight-failed-without-reason' })
            }
            $Reasons += @(Get-ReviewFrameTimingReasons $Stats)
        }
        $Result = if ($Reasons.Count) { 'FAIL' } else { 'PASS' }


        # The video and its contact sheet.
        $Frames = Join-Path $Out 'frames'
        $Video = Join-Path $RunDir "$Name.mp4"
        $Sheet = Join-Path $RunDir "$Name-sheet.png"
        $FrameCount = @(Get-ChildItem $Frames -Filter '*.jpg' -ErrorAction SilentlyContinue).Count
        if ($FrameCount -gt 0) {
            # The game's sound (audio.wav, recorded by the game for the drive): in the video, with
            # the frames stretched to its length, plus a spectrogram and its loudness for the review.
            $Wav = Join-Path $Out 'audio.wav'
            $Probe = Join-Path (Split-Path $Ffmpeg) 'ffprobe.exe'
            if ((Test-Path $Wav) -and (Test-Path $Probe)) {
                $Dur = 0.0
                [void][double]::TryParse((& $Probe -v error -show_entries format=duration -of csv=p=0 $Wav | Select-Object -First 1), [ref]$Dur)
                $Fps = if ($Dur -gt 1) { [Math]::Round($FrameCount / $Dur, 3) } else { 10 }
                & $Ffmpeg -hide_banner -loglevel error -y -framerate $Fps -i (Join-Path $Frames '%05d.jpg') -i $Wav -c:v libx264 -pix_fmt yuv420p -crf 23 -c:a aac -b:a 192k -shortest $Video
                & $Ffmpeg -hide_banner -loglevel error -y -i $Wav -lavfi 'showspectrumpic=s=1600x600:legend=1:fscale=log' (Join-Path $RunDir "$Name-sound.png")
                $Eap = $ErrorActionPreference; $ErrorActionPreference = 'Continue' # ffmpeg reports on stderr
                $Loud = & $Ffmpeg -hide_banner -nostats -i $Wav -af 'volumedetect' -f null - 2>&1 | Select-String 'mean_volume|max_volume'
                $ErrorActionPreference = $Eap
                ($Loud | ForEach-Object { $_.Line -replace '^.*\] ', '' }) -join "`n" | Set-Content -Encoding utf8 (Join-Path $RunDir "$Name-sound.txt")
                # A silent recording is a failed drive: the car always makes sound (engine, tyres, wind).
                # Real drives measure -28 to -31 dBFS mean; a muted game writes -91 dB or -inf.
                $Max = ($Loud | Where-Object { $_.Line -match 'max_volume' } | Select-Object -First 1)
                $Mean = ($Loud | Where-Object { $_.Line -match 'mean_volume' } | Select-Object -First 1)
                $MeanDb = if ($Mean -and $Mean.Line -match 'mean_volume:\s*(-?[\d.]+|-inf)') { $Matches[1] } else { '' }
                $MaxDb = if ($Max -and $Max.Line -match 'max_volume:\s*(-?[\d.]+|-inf)') { $Matches[1] } else { '' }
                if ($MaxDb -eq '-inf' -or $MeanDb -eq '-inf' -or ($MeanDb -and [double]$MeanDb -le -70.0)) {
                    $Reasons += "silent audio (mean $MeanDb dB, max $MaxDb dB)"; $Result = 'FAIL'
                }
            }
            else {
                & $Ffmpeg -hide_banner -loglevel error -y -framerate 10 -i (Join-Path $Frames '%05d.jpg') -c:v libx264 -pix_fmt yuv420p -crf 23 $Video
            }
            $Every = [Math]::Max(1, [Math]::Floor($FrameCount / 12))
            & $Ffmpeg -hide_banner -loglevel error -y -i (Join-Path $Frames '%05d.jpg') -vf "select='not(mod(n\,$Every))',scale=426:-1,tile=4x3" -frames:v 1 -fps_mode vfr $Sheet
            if (-not $KeepFrames -and (Test-Path $Video)) { Remove-Item -Recurse -Force $Frames }
        }
        else { $Reasons += 'no frames'; $Result = 'FAIL' }
        # Close-ups and the review sheet: the numbers fill some verdicts, a person fills the rest.
        $Crops = New-ReviewCrops -RunDir $Out -Ffmpeg $Ffmpeg
        if (Test-Path $Video) { Copy-Item $Video (Join-Path $Out 'video.mp4') -Force }
        if (Test-Path $Sheet) { Copy-Item $Sheet (Join-Path $Out 'sheet.png') -Force }
        Write-ReviewSheet -RunDir $Out -Kind 'preflight' -Title $Name -Result $Result -Reasons ($Reasons -join ',') -Evidence $Visual.Evidence

        $Text = if ($Line) { $Line.Matches[0].Value } else { "PREFLIGHT FAIL road=$Road car=$Car reasons=$($Reasons -join ',')" }
        if ($Timing) {
            Write-Host "  Visual capture: $Text"
            Write-Host "  $Result $Name gameplay p95 $($Timing.Stats.frame_p95_ms) ms, $($Timing.Stats.hitches_over_100ms) hitches $(Get-HitchTimeText $Timing.Stats) $($Reasons -join '; ')"
        } else {
            Write-Host "  $Text"
            if ($Result -eq 'FAIL' -and $Line -and $Line.Matches[0].Groups[1].Value -eq 'PASS') { Write-Host "  FAIL: $($Reasons -join '; ')" }
        }
        if ($LoadingText = Get-LoadingFreezeText $(if ($Timing) { $Timing.Stats } else { $Stats })) { Write-Host "  $LoadingText" }
        $Rows += [pscustomobject]@{
            Road = $Road; Car = $Car; Result = $Result; Reasons = ($Reasons -join '; ')
            Stats = $Stats; TimingStats = if ($Timing) { $Timing.Stats } else { $Stats }
            Power = if ($Timing) { $Timing.Power } else { $Visual.Power }
            Screen = if ($Timing) { $Timing.Screen } else { $Visual.Screen }
            Memory = Get-GpuMemoryVerdict (@($Visual.Power) + @(if ($Timing) { $Timing.Power }) | Where-Object { $_ } | Sort-Object { [double]$_.memory_peak_mb } -Descending | Select-Object -First 1) $Graphics
            View = if ($Visual.View) { $Visual.View.Matches[0].Groups[1].Value } else { '-' }
            Video = "$Name.mp4"; Sheet = "$Name-sheet.png"; Review = "$Name/review.md"
        }
    }
}

# The report.
$Failed = @($Rows | Where-Object { $_.Result -ne 'PASS' })
$Verdict = if ($Failed.Count) { 'FAIL' } else { 'PASS' }
$Md = @("# Pre-flight $Stamp", '', "Commit ``$Commit``, $($Rows.Count) runs of $Seconds s, time $Utc (test places: their own solar noon), seed $Seed. Result: **$Verdict** ($($Rows.Count - $Failed.Count) passed, $($Failed.Count) failed).", '',
    "Graphics $Graphics at $Resolution.$(if ($PlayerMode) { " Player mode: saved live answers '$LiveSet', the sharpened ground, far, high and seat views." })", '',
    '| Road | Car | Result | View | Distance (m) | Mean speed (m/s) | Off road (s) | Rear slip (deg) / backwards (s) | Past the edge (m / s) | Frame p95 (ms) / hitches | White sky (%) | Tile pop-in | Car pop-in | Flashes | Road steps (max cm) | Gaps | Edge lip mean / p95 / max (cm) | Edge jag rms / max (cm), reversals per 10 m (mesh edge offset cm) | Jolts (at borders) | Stuck traffic | Video | Sheet | Review | Reasons |',
    '|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|')
foreach ($R in $Rows) {
    $S = $R.Stats
    $Car = if ($CarNames.ContainsKey($R.Car)) { $CarNames[$R.Car] } else { $R.Car }
    if ($S) {
        $T = $R.TimingStats
        $Pace = if ($T) { "$($T.frame_p95_ms) / $($T.hitches_over_100ms)" } else { '-' }
        if ($FreezeTimes = Get-HitchTimeText $T) { $Pace += " ($FreezeTimes)" }
        if ($Paired -or $PlayerMode) { $Pace += " gameplay, $($S.frame_p95_ms) / $($S.hitches_over_100ms) capture" }
        $Views = Get-PlayerViewText $T
        if ($Views) { $Pace += " ($Views)" }
        $Md += "| $($R.Road) | $Car | $($R.Result) | $($R.View) | $([int]$S.distance_m) | $($S.mean_speed_mps) | $($S.offroad_seconds) | $($S.peak_rear_slip_deg) / $($S.backwards_seconds) | $($S.max_past_edge_m) / $($S.past_edge_seconds) | $Pace | $($S.sky_white_percent) | $($S.tile_popins) | $($S.car_popins) | $($S.flash_frames) | $($S.road_steps) ($($S.max_step_cm)) | $($S.road_gaps) | $($S.edge_lip_mean_cm) / $($S.edge_lip_p95_abs_cm) / $($S.edge_lip_max_cm) | $($S.edge_jag_rms_cm) / $($S.edge_jag_max_cm), $($S.edge_jag_reversals_per_10m) ($($S.edge_jag_mesh_edge_offset_cm)) | $($S.jolts) ($($S.border_jolts)) | $($S.stuck_traffic) | [video]($($R.Video)) | [sheet]($($R.Sheet)) | [review]($($R.Review)) | $($R.Reasons) |"
    } else {
        $Md += "| $($R.Road) | $Car | $($R.Result) | $($R.View) | - | - | - | - | - | - | - | - | - | - | - | - | - | - | - | - | [review]($($R.Review)) | $($R.Reasons) |"
    }
}
# The power state of the drive that the frame times come from (gpu-power.json in its folder): a capped run compares with nothing.
$Md += @('', '## GPU power', '')
foreach ($R in $Rows) { if ($R.Power) { $Md += "- $($R.Road)-$($R.Car): $(Get-GpuPowerText $R.Power)" } }
$Md += @('', '## Screen', '')
foreach ($R in $Rows) { if ($R.Screen) { $Md += "- $($R.Road)-$($R.Car): $(Get-ScreenText $R.Screen)" } }
# The most memory either drive of a run took; over the budget Windows moves memory out and the game freezes.
$Md += @('', '## Video memory', '')
foreach ($R in $Rows) { if ($R.Memory) { $Md += "- $($R.Road)-$($R.Car): $($R.Memory.text)" } }
$MemoryOver = @($Rows | Where-Object { $_.Memory -and $_.Memory.verdict -eq 'over' })
$ScreenHeld = @($Rows | Where-Object { $_.Screen -and $_.Screen.verdict -ne 'free' })
$Untrusted = @($Rows | Where-Object { $_.Power -and $_.Power.verdict -ne 'full' })
$Md += @('', 'Before this pre-flight counts as PASS, look at every run: the frames in <run>/review/ and the close-ups in <run>/review/crops/, then write a verdict for every TODO item and your name in each <run>/review.md, and run scripts\review-check.ps1 on this folder. Real game bugs go in docs/release/bugs.md with the run, the frame and a screenshot.')
$Md | Set-Content -Encoding utf8 (Join-Path $RunDir 'report.md')

if ($ForceSpin) {
    # The negative test passes when every run failed on a spin. It is not a pre-flight of the commit.
    $Missed = @($Rows | Where-Object { $_.Result -ne 'FAIL' -or $_.Reasons -notmatch 'spin-' })
    Write-Host "Report: $(Join-Path $RunDir 'report.md')"
    if ($Missed.Count) { Write-Host "FORCED-SPIN TEST FAILED: no spin FAIL in $(($Missed | ForEach-Object { "$($_.Road)-$($_.Car)" }) -join ', ')"; exit 1 }
    Write-Host 'FORCED-SPIN TEST PASSED: every run failed on the spin'
    exit 0
}

$IndexDir = Join-Path $env:LOCALAPPDATA 'OSDS'
New-Item -ItemType Directory -Force $IndexDir | Out-Null
$Index = Join-Path $IndexDir 'preflight-index.csv'
$Header = 'date,commit,result,runs,roads,cars,report,reasons'
if (-not (Test-Path $Index)) { $Header | Set-Content -Encoding utf8 $Index }
else {
    # An index from before the reasons column gets it (old rows leave it empty).
    $Old = @(Get-Content $Index)
    if ($Old.Count -and $Old[0] -ne $Header) { $Old[0] = $Header; $Old | Set-Content -Encoding utf8 $Index }
}
# Why each failed run failed, in one quoted CSV field.
$Why = ($Failed | ForEach-Object { "$($_.Road)-$($_.Car): $($_.Reasons)" }) -join ' | '
# The game's own checks passing is not enough: the result is UNREVIEWED until scripts\review-check.ps1
# finds a verdict for every item of every run's review.md (it then adds the PASS row playtest.ps1 needs).
$MarkerLines = @("commit $Commit", "result $Verdict")
if ($Paired) {
    $MarkerLines += 'timing paired'
    $MarkerLines += @($Rows | ForEach-Object { "case $($_.Road)-$($_.Car)" })
}
$MarkerLines += @($Rows | Where-Object { $_.Power } | ForEach-Object { "gpu_limit_w $($_.Road)-$($_.Car) $($_.Power.enforced_limit_start_w) $($_.Power.enforced_limit_end_w) $($_.Power.verdict)" })
$MarkerLines += @($Rows | Where-Object { $_.Screen } | ForEach-Object { "screen_hz $($_.Road)-$($_.Car) $($_.Screen.before.refresh_hz) $($_.Screen.after.refresh_hz) $($_.Screen.verdict)" })
$MarkerLines | Set-Content -Encoding utf8 (Join-Path $RunDir 'preflight-auto.txt')
if ($Verdict -eq 'PASS') { $Verdict = 'UNREVIEWED'; $Why = 'the game checks passed; the frames are not reviewed yet' }
"$Stamp,$Commit,$Verdict,$($Rows.Count),$($Roads -join ' '),$($Cars -join ' '),$(Join-Path $RunDir 'report.md'),`"$($Why -replace '"', '""')`"" | Add-Content -Encoding utf8 $Index

Write-Host "Report: $(Join-Path $RunDir 'report.md')"
if ($MemoryOver.Count) { Write-Host "WARNING: VIDEO MEMORY OVER THE BUDGET: $(($MemoryOver | ForEach-Object { "$($_.Road)-$($_.Car)" }) -join ', ') (fails nothing; see the report)" }
if ($Untrusted.Count) { Write-Host "SPEED NOT COMPARABLE (GPU power capped or not read): $(($Untrusted | ForEach-Object { "$($_.Road)-$($_.Car)" }) -join ', ')" }
if ($ScreenHeld.Count) { Write-Host "SPEED NOT COMPARABLE (limited by the screen or the frame cap, or not known): $(($ScreenHeld | ForEach-Object { "$($_.Road)-$($_.Car)" }) -join ', ')" }
if ($Failed.Count) { Write-Host "PRE-FLIGHT FAILED: $(($Failed | ForEach-Object { "$($_.Road)-$($_.Car)" }) -join ', ')"; exit 1 }
Write-Host 'PRE-FLIGHT CHECKS PASSED, NOT REVIEWED YET: look at each run''s review\ frames and close-ups, fill every review.md, then run:'
Write-Host "  powershell -ExecutionPolicy Bypass -File scripts\review-check.ps1 `"$RunDir`""
exit 0
