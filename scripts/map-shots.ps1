<#
.SYNOPSIS
  The round map's names at every zoom step, at a town, a highway and a random US place: screenshots
  and the cost in frame time (issue #172).

.DESCRIPTION
  For each place it starts one game (editor binaries, -game, offline weather, the GPU test lock) with
  -OsdsMapShots. The game puts the round map on Always, then from the chase view and from the driver's
  seat takes one picture per zoom step (0 closest .. 4 widest) and logs one MAPSHOT line each: the labels
  placed, what the names' gather, layout and drawing cost, and the frame time with and without them
  (osds.Hud.MapLabels). It changes no saved setting and quits itself.

  Output: Saved\Review\<yyyyMMdd-HHmm>-<commit>\mapshots-<place>\ (map-<place>-<view>-zoom<n>.png,
  game.log, mapshots.txt with the MAPSHOT lines). Open the pictures before you call the map done.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\map-shots.ps1
  powershell -ExecutionPolicy Bypass -File scripts\map-shots.ps1 -Places pella-ia -ShowWindow
#>
param(
    # Show the game's window (default: off screen, -RenderOffScreen).
    [switch]$ShowWindow,
    # name=lat,lon or name=lat,lon|Road Name (start on that road). A town, a highway (US-101) and a random place from data\test-places.json (a city grid).
    [string[]]$Places = @('pella-ia=41.4080,-92.9163', 'us-101-oregon=45.8918,-123.9615', 'us-detroit-mi=42.3500,-83.0600'),
    [string]$Car = 'mustang65',
    [string]$Graphics = 'ultra',
    [string]$EngineDir = $(if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.8' }),
    [int]$TimeoutMinutes = 20,
    [int]$LockTimeoutMinutes = 120,
    [string]$OutRoot = ''
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
. (Join-Path $PSScriptRoot 'ReviewLib.ps1')
$Root = Split-Path -Parent $PSScriptRoot
$Project = Join-Path $Root 'OSDS.uproject'
$Editor = Join-Path $EngineDir 'Engine\Binaries\Win64\UnrealEditor.exe'
if (-not (Test-Path $Editor)) { Write-Host "No Unreal Editor at $Editor (set -EngineDir or UE_ROOT)."; exit 2 }
$Places = @($Places | ForEach-Object { $_ -split ';' } | Where-Object { $_ })
$env:UE_SKIP_UBT_SDK_SETUP = '1'
$OutRoot = if ($OutRoot) { Join-Path $OutRoot ((Get-Date -Format 'yyyyMMdd-HHmm') + '-' + (git -C $Root rev-parse --short HEAD)) } else { Get-ReviewRoot $Root }
$Failed = @()

foreach ($Place in $Places) {
    $Name, $LatLon = $Place -split '=', 2
    $StartRoad = ''
    if ($LatLon -match '\|') { $LatLon, $StartRoad = $LatLon -split '\|', 2 }
    $RunDir = Join-Path $OutRoot "mapshots-$Name"
    New-Item -ItemType Directory -Force $RunDir | Out-Null
    $Log = Join-Path $RunDir 'game.log'
    $GameArgs = @("`"$Project`"", '-game', '-OsdsWorld', "-OsdsStart=$LatLon", $(if ($StartRoad) { "`"-OsdsStartRoad=$StartRoad`"" } else { '' }), '-OsdsNoLive', '-OsdsNoNeural', "-OsdsGraphics=$Graphics",
        '-OsdsUtc=2026-11-12T17:00:00Z', "-OsdsCar=$Car", "`"-OsdsMapShots=$RunDir`"", "-OsdsMapShotsTag=$Name",
        '-DPCVars=osds.Traffic.Cars=0,sc.Feature.Traffic=0,sc.Feature.Aircraft=0',
        '-NoLiveCoding', '-nosplash', '-unattended', '-log', "`"-abslog=$Log`"") + @(Get-TestWindowArgs $ShowWindow) + @(Get-NativeResolution)
    ("`"$Editor`" " + ($GameArgs -join ' ')) | Set-Content -Encoding utf8 (Join-Path $RunDir 'command-line.txt')
    if (-not (Enter-EditorLock -GpuTest -TimeoutMinutes $LockTimeoutMinutes -Why "map shots $Name on $Root")) { exit 1 }
    $TimedOut = $false
    try {
        $P = Start-Process -FilePath $Editor -ArgumentList ($GameArgs -join ' ') -PassThru
        if (-not $P.WaitForExit($TimeoutMinutes * 60 * 1000)) { Stop-ProcessTree -ProcessId $P.Id; $TimedOut = $true }
    }
    finally { Exit-EditorLock }
    $Done = (Test-Path $Log) -and (Select-String -Path $Log -Pattern 'MAPSHOTS DONE' -Quiet)
    if (Test-Path $Log) { Select-String -Path $Log -Pattern 'MAPSHOT ' | ForEach-Object { $_.Line } | Set-Content -Encoding utf8 (Join-Path $RunDir 'mapshots.txt') }
    $Shots = @(Get-ChildItem $RunDir -Filter '*.png' -ErrorAction SilentlyContinue)
    $State = if ($TimedOut) { 'TIMED OUT' } elseif (-not $Done) { 'NOT DONE' } else { 'DONE' }
    Write-Host "MAPSHOTS $State place=$Name shots=$($Shots.Count) dir=$RunDir"
    if ($State -ne 'DONE') { $Failed += $Name }
}
if ($Failed.Count) { Write-Host "MAP SHOTS FAILED: $($Failed -join ', ')"; exit 1 }
Write-Host "MAP SHOTS DONE: $OutRoot\mapshots-<place>\"
exit 0
