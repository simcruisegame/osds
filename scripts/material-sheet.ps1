<#
.SYNOPSIS
  Material sheets (issue #178): the same places at the same two suns, for side-by-side checks of
  how each wall material answers light.

.DESCRIPTION
  Builds the editor target, then for every pose in lab\realism\material-poses.json and every time
  of day opens the game once under the PC-wide editor lock (-OsdsDriveCapture -OsdsRealismPose),
  clear sky, and writes realism-<pose>.png into Saved\Material\<Label>\<time>\. Compare two labels
  (before and after a change) with scripts\material-sheet.py.

.PARAMETER Label
  Folder name under Saved\Material (for example before, after).

.PARAMETER Times
  Local solar hours, default 8.5 (morning, low raking sun) and 12.5 (noon).

.PARAMETER Pose
  Only this pose.

.PARAMETER NoBuild
  Skip the build (the editor binaries must be current).

.PARAMETER Date
  The day of the sun (default 2026-10-15); .PARAMETER TimeoutMinutes stops one capture after that long (default 15);
  -LockTimeoutMinutes how long to wait for the editor lock; -ExtraArgs more editor arguments (for example
  -OsdsNoMaterialLayer for the "before" frames); -EngineDir the Unreal Engine 5.8 directory.

.PARAMETER ExecExtra
  Console commands run at start (comma separated), for example 'OSDS.Env.Look ExposureCompensation -0.1'.
#>
param(
    [Parameter(Mandatory)][string]$Label,
    [double[]]$Times = @(8.5, 12.5),
    [string]$Pose = '',
    [switch]$NoBuild,
    [string]$Graphics = 'ultra',
    [string]$Date = '2026-10-15',
    [int]$TimeoutMinutes = 15,
    [int]$LockTimeoutMinutes = 90,
    [string]$ExecExtra = '',
    [string]$ExtraArgs = '',
    [string]$EngineDir = $(if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.8' })
)
$env:UE_SKIP_UBT_SDK_SETUP = '1'
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
$Root = Split-Path -Parent $PSScriptRoot
$Project = Join-Path $Root 'OSDS.uproject'
$Editor = Join-Path $EngineDir 'Engine\Binaries\Win64\UnrealEditor.exe'
$BuildBat = Join-Path $EngineDir 'Engine\Build\BatchFiles\Build.bat'
$Poses = @((Get-Content -Raw (Join-Path $Root 'lab\realism\material-poses.json') | ConvertFrom-Json).poses)
if ($Pose) { $Poses = @($Poses | Where-Object { $_.name -eq $Pose }) }
if ($Poses.Count -eq 0) { Write-Host "No pose named '$Pose'."; exit 2 }
$Inv = [Globalization.CultureInfo]::InvariantCulture
$Missing = 0
if (-not (Test-Path $Editor)) { Write-Host "No Unreal Editor at $Editor (set -EngineDir or UE_ROOT)."; exit 2 }
if (-not $NoBuild) {
    $BuildExit = Invoke-LockedBuild -BuildBat $BuildBat -BuildArgs @('OSDSEditor', 'Win64', 'Development', "-Project=$Project", '-WaitMutex', '-NoHotReloadFromIDE') -Why "material sheet build on $Root" -TimeoutMinutes $LockTimeoutMinutes
    if ($BuildExit -ne 0) { Write-Host 'BUILD FAILED'; exit 1 }
}
foreach ($T in $Times) {
    $Out = Join-Path $Root "Saved\Material\$Label\$($T.ToString('00.0', $Inv))"
    New-Item -ItemType Directory -Force $Out | Out-Null
    foreach ($P in $Poses) {
        # Local solar time to UTC: solar hour = UTC hour + longitude / 15.
        $Utc = ([datetime]::ParseExact($Date, 'yyyy-MM-dd', $Inv)).AddHours($T - $P.lon / 15.0)
        $PoseArg = "$($P.name),$($P.lat.ToString($Inv)),$($P.lon.ToString($Inv)),$($P.heading),$($P.hfov),$($P.snap),0,$(if ($P.turn) { $P.turn } else { 0 })"
        $ArgLine = "`"$Project`" -game -windowed -ResX=1600 -ResY=900 -nosplash -unattended -OsdsStart=$($P.lat.ToString($Inv)),$($P.lon.ToString($Inv)) " +
            "-OsdsDriveCapture `"-OsdsDriveCaptureOut=$Out`" -OsdsRealismPose=$PoseArg " +
            "-OsdsUtc=$($Utc.ToString('yyyy-MM-ddTHH:mm:ssZ')) -OsdsMonth=$($Utc.Month) -OsdsCloud=0 -OsdsGraphics=$Graphics " +
            "`"-ExecCmds=osds.Traffic.Cars 0$(if ($ExecExtra) { ',' + $ExecExtra })`" -log=OsdsMaterial.log -NoLiveCoding $ExtraArgs"
        if (-not (Enter-EditorLock -TimeoutMinutes $LockTimeoutMinutes -Why "material sheet $Label $($P.name) $T h on $Root")) { exit 1 }
        try {
            Write-Host "Capturing $($P.name) at $T h solar"
            $Proc = Start-Process -FilePath $Editor -ArgumentList $ArgLine -PassThru
            if (-not $Proc.WaitForExit($TimeoutMinutes * 60 * 1000)) {
                Stop-ProcessTree -ProcessId $Proc.Id
                Write-Host "TIMED OUT: $($P.name) at $T h."
            }
        }
        finally { Exit-EditorLock }
        $Src = Join-Path $Out "realism-$($P.name).png"
        if (Test-Path $Src) { Move-Item -Force $Src (Join-Path $Out "$($P.name).png"); Write-Host "FRAME $(Join-Path $Out "$($P.name).png")" }
        else { Write-Host "NO FRAME for $($P.name) at $T h"; $Missing++ }
    }
}
if ($Missing -gt 0) { Write-Host "$Missing frame(s) missing."; exit 1 }
