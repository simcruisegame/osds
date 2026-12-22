<#
.SYNOPSIS
  Records shots for the intro film: every frame, at an even 60 a second, from the film cameras.

.DESCRIPTION
  One shot is one game run (editor binaries, the GPU test lock). The robot drives, or the race bot with -Race.
  The game counts from the moment the car first moves, records -For seconds from -From, and closes itself.
  -WorldBuild S: the place appears layer by layer, one
  every S seconds (angle 6). -PhysicsView: the forces on the car are drawn over it (osds.Hud.Physics).
  Angles: 0 trackside, 1 wheel, 2 nose, 3 helicopter, 4 low chase, 5 fly-over, 6 slow flight down the street, 7 across the track to the stands, 8 straight down (-OsdsFilmHeight=600,250,90: metres, one per cut); a list cuts between them every -Cut seconds.
  Output: <OutRoot>\<Name>\00001.png ... and game.log. The cut and the titles: lab\film\make_film.py.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\film.ps1 -Name race -Race -Start '-OsdsTrack=daytona' -Car nextgenstock -Angles 0,1,2 -From 12 -For 10 -ShowWindow
#>
param(
    [Parameter(Mandatory = $true)][string]$Name,
    [string]$Start = '-OsdsBundledStart',
    [string]$Car = 'porsche992',
    [string]$Angles = '0,1,2',
    [double]$From = 4,
    [double]$For = 6,
    [double]$Cut = 2,
    [switch]$Race,
    [double]$WorldBuild = 0,
    [switch]$PhysicsView,
    [string]$Utc = '2026-11-12T17:00:00Z',
    [string]$Graphics = 'ultra',
    [switch]$ShowWindow,
    [string]$OutRoot = '',
    [string]$EngineDir = $(if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.8' }),
    [int]$TimeoutMinutes = 25,
    [int]$LockTimeoutMinutes = 120,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$ExtraArgs = @()
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
$Root = Split-Path -Parent $PSScriptRoot
$Project = Join-Path $Root 'OSDS.uproject'
$Editor = Join-Path $EngineDir 'Engine\Binaries\Win64\UnrealEditor.exe'
if (-not (Test-Path $Editor)) { Write-Host "No Unreal Editor at $Editor (set -EngineDir or UE_ROOT)."; exit 2 }
if (-not $OutRoot) { $OutRoot = Join-Path $Root 'Saved\Film' }
$RunDir = Join-Path $OutRoot $Name
if (Test-Path $RunDir) { Remove-Item -Recurse -Force $RunDir }
New-Item -ItemType Directory -Force $RunDir | Out-Null
$Shots = Join-Path $Root 'Saved\Screenshots'
$Log = Join-Path $RunDir 'game.log'
$Inv = [Globalization.CultureInfo]::InvariantCulture
$GameArgs = @("`"$Project`"", '-game', '-OsdsWorld', $Start, '-OsdsNoLive', "-OsdsGraphics=$Graphics", "-OsdsUtc=$Utc", "-OsdsCar=$Car",
    "-OsdsFilm=$Angles", "-OsdsFilmCut=$($Cut.ToString($Inv))", "-OsdsFilmFrom=$($From.ToString($Inv))", "-OsdsFilmFor=$($For.ToString($Inv))",
    '-NoLiveCoding', '-nosplash', '-unattended', '-log', "`"-abslog=$Log`"", '-ResX=1920', '-ResY=1080', '-ForceRes', '-OsdsWindowRes=1920x1080', '-OsdsNativeRes=1920x1080')
if ($Race) { $GameArgs += @('-OsdsRace=5', '-OsdsRaceBot', '-OsdsRaceCars=11', '-OsdsRaceLaps=5') }
elseif ($WorldBuild -gt 0) { $GameArgs += @('-OsdsFilmStill', '-OsdsBuildCaption', "-OsdsWorldBuild=$($WorldBuild.ToString($Inv))") }
else { $GameArgs += @('-OsdsPreflight', '-OsdsPreflightNoFrames', "-OsdsPreflightRoad=$Name", '-OsdsPreflightSeconds=240', "`"-OsdsPreflightOut=$RunDir\robot`"") }
if ($PhysicsView) { $GameArgs += '-OsdsPhysicsView' }
$GameArgs += if ($ShowWindow) { '-Windowed' } else { '-RenderOffScreen' }
$GameArgs += $ExtraArgs
("`"$Editor`" " + ($GameArgs -join ' ')) | Set-Content -Encoding utf8 (Join-Path $RunDir 'command-line.txt')
if (-not (Enter-EditorLock -GpuTest -TimeoutMinutes $LockTimeoutMinutes -Why "film shot $Name on $Root")) { exit 1 }
$Began = Get-Date
$TimedOut = $false
try {
    $P = Start-Process -FilePath $Editor -ArgumentList ($GameArgs -join ' ') -PassThru
    if (-not $P.WaitForExit($TimeoutMinutes * 60 * 1000)) { Stop-ProcessTree -ProcessId $P.Id; $TimedOut = $true }
}
finally { Exit-EditorLock }
# Only this run's pictures: written since it began.
$New = @(Get-ChildItem $Shots -Recurse -Include '*.png', '*.bmp' -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -ge $Began } | Sort-Object LastWriteTime, Name)
$I = 0
foreach ($F in $New) { $I++; Move-Item $F.FullName (Join-Path $RunDir ('{0:D5}{1}' -f $I, $F.Extension)) }
$Done = (Test-Path $Log) -and (Select-String -Path $Log -Pattern 'FILM DONE' -Quiet)
$State = if ($TimedOut) { 'TIMED OUT' } elseif (-not $Done) { 'NOT DONE' } else { 'DONE' }
if (Test-Path $Log) {
    # A shot that waited jumps where it goes on: the car drove meanwhile.
    Select-String -Path $Log -Pattern 'FILM SIZE', 'FILM FAILED', 'FILM HELD' | ForEach-Object { Write-Host "  $($_.Line)" }
}
Write-Host "FILM $State name=$Name frames=$I dir=$RunDir"
if ($State -ne 'DONE') { exit 1 }
exit 0
