<#
.SYNOPSIS
  Seat exposure with the sun ahead and behind (#286): twelve matched views, now and with each candidate change.

.DESCRIPTION
  Opens the game once per view of lab\look\seat-views.json (six places, both ways along the road) under the PC-wide editor
  lock. The parked car is photographed from the driver's seat with the exposure as it is, with each candidate alone, and
  as it is again (now2: what differs from now is noise). Then lab\look\seat_exposure.py prints the metered and final
  exposure and the share of sky and road close to white. Output: Saved\SeatExposure\<time>. Exit 1 if a view is not usable.
  The numbers do not choose: the pictures do, judged blind, one change at a time.

.PARAMETER View
  driver (default) or chase: outside views must not change with any candidate.

.PARAMETER Place
  Only this place (a name from seat-views.json).

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\seat-exposure.ps1
#>
param(
    [ValidateSet('driver', 'chase')][string]$View = 'driver',
    [string]$Place = '',
    [string]$Graphics = 'high',
    [int]$TimeoutMinutes = 15,
    [int]$LockTimeoutMinutes = 60,
    [string]$EngineDir = $(if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.8' })
)

$env:UE_SKIP_UBT_SDK_SETUP = '1'
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
$Root = Split-Path -Parent $PSScriptRoot
$Project = Join-Path $Root 'OSDS.uproject'
$Editor = Join-Path $EngineDir 'Engine\Binaries\Win64\UnrealEditor.exe'
if (-not (Test-Path $Editor)) { Write-Host "No Unreal Editor at $Editor (set -EngineDir or UE_ROOT)."; exit 2 }
$Views = Get-Content -Raw (Join-Path $Root 'lab\look\seat-views.json') | ConvertFrom-Json
$Places = @($Views.places | Where-Object { -not $Place -or $_.name -eq $Place })
if ($Places.Count -eq 0) { Write-Host "No place named '$Place' in lab\look\seat-views.json."; exit 2 }

$Out = Join-Path $Root "Saved\SeatExposure\$(Get-Date -Format 'yyyyMMdd-HHmmss')"
New-Item -ItemType Directory -Force $Out | Out-Null
# Every line states both switches; the capture puts them back before the next.
$Variants = Join-Path $Out 'variants.txt'
@(
    'now=osds.Look.SeatCloseStops 0;osds.Look.SeatBiasZero 0'
    'close07=osds.Look.SeatCloseStops 0.7;osds.Look.SeatBiasZero 0'
    'close10=osds.Look.SeatCloseStops 1.0;osds.Look.SeatBiasZero 0'
    'bias0=osds.Look.SeatCloseStops 0;osds.Look.SeatBiasZero 1'
    'now2=osds.Look.SeatCloseStops 0;osds.Look.SeatBiasZero 0'
) | Set-Content -Encoding ascii $Variants

$Inv = [Globalization.CultureInfo]::InvariantCulture
foreach ($P in $Places) {
    foreach ($Sun in 'ahead', 'behind') {
        $Name = "$($P.name)-$Sun"
        $Dir = Join-Path $Out $Name
        New-Item -ItemType Directory -Force $Dir | Out-Null
        # South with the sun ahead, north with it behind: the two ways along the same road.
        $Bearing = if ($Sun -eq 'ahead') { 190 } else { 10 }
        $Start = "-OsdsStart=$($P.lat.ToString($Inv)),$($P.lon.ToString($Inv)),$Bearing"
        $ArgLine = "`"$Project`" -game -windowed -ResX=1920 -ResY=1080 -nosplash -unattended $Start " +
            "-OsdsDriveCapture `"-OsdsDriveCaptureOut=$Dir`" `"-OsdsDriveAB=$Variants`" -OsdsDriveABPreset=$Graphics -OsdsDriveABView=$View -OsdsDriveABSettle=20 " +
            "-OsdsSunAt=$Sun -OsdsUtc=$($Views.day)T18:00:00Z -OsdsTimeScale=0 -OsdsMonth=$(([datetime]$Views.day).Month) -OsdsCloud=0.1 -OsdsGraphics=$Graphics " +
            "`"-ExecCmds=osds.Traffic.Cars 0`" `"-abslog=$(Join-Path $Dir 'game.log')`" -NoLiveCoding"
        if (-not (Enter-EditorLock -TimeoutMinutes $LockTimeoutMinutes -Why "seat exposure $Name on $Root")) { exit 1 }
        try {
            Write-Host "Capturing $Name"
            $Proc = Start-Process -FilePath $Editor -ArgumentList $ArgLine -PassThru
            if (-not $Proc.WaitForExit($TimeoutMinutes * 60 * 1000)) {
                Stop-ProcessTree -ProcessId $Proc.Id
                Write-Host "TIMED OUT: $Name did not finish in $TimeoutMinutes min and was stopped."
            }
        }
        finally { Exit-EditorLock }
    }
}
& uv run --quiet --no-project --with numpy --with pillow python (Join-Path $Root 'lab\look\seat_exposure.py') $Out
exit $LASTEXITCODE
