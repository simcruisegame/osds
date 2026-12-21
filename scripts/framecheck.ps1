<#
.SYNOPSIS
  Measures frame times and stalls while the pre-flight robot drives fast on a real road.

.DESCRIPTION
  The same robot as scripts\preflight.ps1, but with no screenshots (they cost frame time) and at a
  set speed instead of the road's limit, on a chosen graphics preset and window size. The game
  writes one line per run:
    PREFLIGHT FRAMES road=<road> car=<car> mean=<m/s> frames=<n> p50=<ms> p99=<ms> worst=<ms> over33=<n> over50=<n> over100=<n>
  and one "stall <ms> at <m>" line for each frame over 50 ms. This script prints them and writes
  Saved\FrameCheck\<time>\report.md. It does not count as a pre-flight (no index entry).

  -Watchdog is the Hitch watchdog test: two fixed drives (a robot lap of Laguna Seca at 110 km/h
  for 150 s and Ocean Drive at 60 km/h for 90 s, the lowered Miata). It fails (exit code 1) when a
  frame after the warm-up is longer than 50 ms, or when a run gives no PREFLIGHT FRAMES line, and
  it prints the game's HITCH lines, which name what ran in each long frame (World/OsdsHitch.h).
  HITCH lines from the warm-up are printed too; only frames after the warm-up are judged.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\framecheck.ps1 -Roads nebraska,big-sur -Kmh 130 -Graphics ultra
  powershell -ExecutionPolicy Bypass -File scripts\framecheck.ps1 -Watchdog
#>
param(
    [string[]]$Roads = @('nebraska', 'big-sur', 'dragon'),
    [string]$Car = 'mustang65',
    [int]$Kmh = 130,
    [int]$Seconds = 60,
    [string]$Graphics = 'ultra',
    [int]$ResX = 1920,
    [int]$ResY = 1080,
    [string]$Utc = '2026-11-12T17:00:00Z',
    [string]$ExtraArgs = '',
    # A packaged game (scripts\package.ps1) instead of the editor: the editor runs 2-3 times slower.
    [string]$Exe = '',
    [string]$EngineDir = $(if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.8' }),
    [int]$TimeoutMinutes = 15,
    [int]$LockTimeoutMinutes = 120,
    # The Hitch watchdog test: the two fixed drives, and exit code 1 on any frame over 50 ms after the warm-up.
    [switch]$Watchdog
)

# A game launched while another checkout builds waits on the UBT mutex in ValidatePlatforms; skip it (see check.ps1).
$env:UE_SKIP_UBT_SDK_SETUP = '1'
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
. (Join-Path $PSScriptRoot 'GpuPower.ps1')
$Root = Split-Path -Parent $PSScriptRoot
$Project = Join-Path $Root 'OSDS.uproject'
$Editor = Join-Path $EngineDir 'Engine\Binaries\Win64\UnrealEditor.exe'
if ($Exe) { $Editor = (Resolve-Path $Exe).Path }
if (-not (Test-Path $Editor)) { Write-Host "No Unreal Editor at $Editor (set -EngineDir or UE_ROOT)."; exit 2 }
$Roads = @($Roads | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
# The same starts as scripts\preflight.ps1.
$Defs = @{
    'ocean-drive' = @('-OsdsBundledStart')
    'dragon'      = @('-OsdsStart=35.4792763,-83.9327265', '"-OsdsStartRoad=Calderwood Highway"')
    'nebraska'    = @('-OsdsStart=40.56724,-96.5909', '"-OsdsStartRoad=Princeton Road"')
    'big-sur'     = @('-OsdsStart=36.363197,-121.900041', '"-OsdsStartRoad=Cabrillo Highway"')
    'mackinac'    = @('-OsdsStart=45.817,-84.728')
    'seven-mile'  = @('-OsdsStart=24.706,-81.154')
    'high-five'   = @('-OsdsStart=32.925,-96.764')
    # The start/finish line of the track (data\tracks\tracks.json); the robot laps its racing surface.
    'lagunaseca'  = @('-OsdsTrack=lagunaseca')
}
# The watchdog's drives are fixed, so that two runs compare.
$Fixed = @{ 'lagunaseca' = @{ Kmh = 110; Seconds = 150 }; 'ocean-drive' = @{ Kmh = 60; Seconds = 90 } }
if ($Watchdog) {
    $Roads = @('lagunaseca', 'ocean-drive')
    if (-not $PSBoundParameters.ContainsKey('Car')) { $Car = 'nb2001_lowered' }
}
$Failures = @()
$Stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$RunDir = Join-Path $Root "Saved\FrameCheck\$Stamp"
New-Item -ItemType Directory -Force $RunDir | Out-Null
$Md = @("# Frame check $Stamp", '', "$(if ($Exe) { "Packaged $Exe. " })Commit ``$(git -C $Root rev-parse --short HEAD)``, $Car$(if ($Watchdog) { ', the Hitch watchdog drives' } else { " at $Kmh km/h, $Seconds s" }), $Graphics, ${ResX}x$ResY, no screenshots. $ExtraArgs", '')
foreach ($Road in $Roads) {
    if (-not $Defs.ContainsKey($Road)) { Write-Host "Unknown road $Road"; continue }
    $Out = Join-Path $RunDir $Road
    if ($Watchdog) { $Kmh = $Fixed[$Road].Kmh; $Seconds = $Fixed[$Road].Seconds }
    New-Item -ItemType Directory -Force $Out | Out-Null
    $Log = Join-Path $Out 'game.log'
    $Args = @("`"$Project`"", '-game', '-OsdsWorld', '-OsdsNoLive', '-OsdsNoNeural', "-OsdsGraphics=$Graphics", "-OsdsUtc=$Utc",
        "-OsdsCar=$Car", '-OsdsPreflight', '-OsdsPreflightNoFrames', "-OsdsPreflightKmh=$Kmh", "-OsdsPreflightRoad=$Road",
        "-OsdsPreflightSeconds=$Seconds", "`"-OsdsPreflightOut=$Out`"", '-NoLiveCoding', '-windowed', "-ResX=$ResX", "-ResY=$ResY",
        '-nosplash', '-unattended', '-log', "`"-abslog=$Log`"") + $Defs[$Road]
    if ($Exe) { $Args = $Args[2..($Args.Count - 1)] + '-OsdsWorld' }
    if ($ExtraArgs) { $Args += $ExtraArgs }
    if (-not (Enter-EditorLock -TimeoutMinutes $LockTimeoutMinutes -Why "frame check $Road on $Root")) { exit 1 }
    $PowerLog = Start-GpuPowerLog $Out
    try {
        Write-Host "Frame check: $Road"
        $P = Start-Process -FilePath $Editor -ArgumentList ($Args -join ' ') -PassThru
        if (-not $P.WaitForExit($TimeoutMinutes * 60 * 1000)) { Stop-ProcessTree -ProcessId $P.Id; Write-Host '  timed out' }
    }
    finally { $Power = Stop-GpuPowerLog $PowerLog; Exit-EditorLock }
    $Lines = if (Test-Path $Log) { @(Select-String -Path $Log -Pattern 'PREFLIGHT (FRAMES|PASS|FAIL) .*|Pre-flight: stall .*' | ForEach-Object { $_.Matches[0].Value }) } else { @('no log') }
    $Lines = @($Lines) + (Get-GpuPowerText $Power)
    $Lines | ForEach-Object { Write-Host "  $_" }
    $Md += "## $Road"; $Md += ''; $Md += ($Lines | ForEach-Object { "    $_" }); $Md += ''
    if ($Watchdog) {
        $Hitches = if (Test-Path $Log) { @(Select-String -Path $Log -Pattern 'HITCH frame .*' | ForEach-Object { $_.Matches[0].Value }) } else { @() }
        $Hitches | ForEach-Object { Write-Host "  $_" }
        $Md += ($Hitches | ForEach-Object { "    $_" }); $Md += ''
        $Frames = @($Lines | Where-Object { $_ -match 'PREFLIGHT FRAMES' }) | Select-Object -Last 1
        if (-not $Frames) { $Failures += "${Road}: no PREFLIGHT FRAMES line" }
        elseif ($Frames -match 'over50=(\d+)') {
            if ([int]$Matches[1] -gt 0) { $Failures += "${Road}: $($Matches[1]) frames over 50 ms after the warm-up ($(if ($Frames -match 'worst=(\S+)') { $Matches[1] }) worst)" }
        }
        else { $Failures += "${Road}: no frame times in the PREFLIGHT FRAMES line" }
    }
}
if ($Watchdog) {
    $Verdict = if ($Failures.Count) { "HITCH WATCHDOG FAIL: $($Failures -join '; ')" } else { 'HITCH WATCHDOG PASS: no frame over 50 ms after the warm-up' }
    $Md += $Verdict
    Write-Host $Verdict
}
$Md | Set-Content -Encoding utf8 (Join-Path $RunDir 'report.md')
Write-Host "Report: $(Join-Path $RunDir 'report.md')"
if ($Watchdog -and $Failures.Count) { exit 1 }
