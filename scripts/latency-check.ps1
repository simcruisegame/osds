<#
.SYNOPSIS
  The input-delay budget check: stick to picture at a 30 fps cap, and fail above 100 ms.

.DESCRIPTION
  Starts the game on Ocean Drive (the bundled start, offline) with -OsdsLatencyProbe and the frame
  cap of this one run set to -Fps (osds.FrameCap, default 30; the game's own pacing settings do not
  change). The probe steps the stick fully left and right through the real input stack and writes,
  for each trial, the frames and milliseconds to the first frame whose rack moved plus that frame's
  game-to-render time, then:
    OsdsLatency summary: <n> trials, mean <ms>, median <ms>, max <ms>, mean <frames> frames
  This script prints the lines and the median, and exits 1 when the median is above -BudgetMs
  (100 ms: the budget of the 3.x gameplay plan, three frames at 30 fps) or when no summary came.
  Display scan-out is not in the number (add about half a refresh).

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\latency-check.ps1
  powershell -ExecutionPolicy Bypass -File scripts\latency-check.ps1 -Fps 60 -BudgetMs 60
#>
param(
    [int]$Fps = 30,
    [double]$BudgetMs = 100,
    [string]$Car = 'nb2001_lowered',
    [string]$Graphics = 'medium',
    [int]$ResX = 1920,
    [int]$ResY = 1080,
    [string]$Utc = '2026-11-12T17:00:00Z',
    [string]$EngineDir = $(if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.8' }),
    [int]$TimeoutMinutes = 15,
    [int]$LockTimeoutMinutes = 120
)

# A game launched while another checkout builds waits on the UBT mutex in ValidatePlatforms; skip it (see check.ps1).
$env:UE_SKIP_UBT_SDK_SETUP = '1'
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
$Root = Split-Path -Parent $PSScriptRoot
$Project = Join-Path $Root 'OSDS.uproject'
$Editor = Join-Path $EngineDir 'Engine\Binaries\Win64\UnrealEditor.exe'
if (-not (Test-Path $Editor)) { Write-Host "No Unreal Editor at $Editor (set -EngineDir or UE_ROOT)."; exit 2 }
$Stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$RunDir = Join-Path $Root "Saved\LatencyCheck\$Stamp"
New-Item -ItemType Directory -Force $RunDir | Out-Null
$Log = Join-Path $RunDir 'game.log'
$Args = @("`"$Project`"", '-game', '-OsdsWorld', '-OsdsNoLive', '-OsdsNoNeural', '-OsdsBundledStart', "-OsdsGraphics=$Graphics", "-OsdsUtc=$Utc",
    "-OsdsCar=$Car", '-OsdsLatencyProbe', "-dpcvars=osds.FrameCap=$Fps", '-NoLiveCoding', '-windowed', "-ResX=$ResX", "-ResY=$ResY",
    '-nosplash', '-unattended', '-log', "`"-abslog=$Log`"")
if (-not (Enter-EditorLock -TimeoutMinutes $LockTimeoutMinutes -Why "latency check on $Root")) { exit 1 }
try {
    Write-Host "Latency check: $Car on Ocean Drive, $Graphics, ${ResX}x$ResY, $Fps fps cap, budget $BudgetMs ms"
    $P = Start-Process -FilePath $Editor -ArgumentList ($Args -join ' ') -PassThru
    if (-not $P.WaitForExit($TimeoutMinutes * 60 * 1000)) { Stop-ProcessTree -ProcessId $P.Id; Write-Host '  timed out' }
}
finally { Exit-EditorLock }
$Lines = if (Test-Path $Log) { @(Select-String -Path $Log -Pattern 'OsdsLatency(:| summary:).*|Frame pacing: .*' | ForEach-Object { $_.Matches[0].Value }) } else { @() }
$Lines | ForEach-Object { Write-Host "  $_" }
$Lines | Set-Content -Encoding utf8 (Join-Path $RunDir 'latency.txt')
$Summary = @($Lines | Where-Object { $_ -match 'summary: \d+ trials' }) | Select-Object -Last 1
if (-not $Summary -or $Summary -notmatch 'median ([\d.]+) ms') { Write-Host "LATENCY CHECK FAIL: no summary line (log: $Log)"; exit 1 }
$Median = [double]::Parse($Matches[1], [cultureinfo]::InvariantCulture)
if ($Median -gt $BudgetMs) { Write-Host "LATENCY CHECK FAIL: median $Median ms at a $Fps fps cap is above the $BudgetMs ms budget"; exit 1 }
Write-Host "LATENCY CHECK PASS: median $Median ms at a $Fps fps cap (budget $BudgetMs ms)"
