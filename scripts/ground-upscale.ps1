<#
.SYNOPSIS
  Times the ground pictures at four times the size (World/OsdsGroundUpscale) on this PC's graphics card, offline,
  on photographs already in the map cache, and writes before and after crops.

.DESCRIPTION
  Runs the OsdsGroundUpscale commandlet in UnrealEditor-Cmd with -AllowCommandletRendering (the network needs the card;
  no game, no window) under the GPU test lock and the editor lock. Builds nothing: run scripts\check.ps1 first.
  Prints the seconds per tile, how many fit in osds.Ground.UpscaleSeconds, the video memory, and the path of the log.

.PARAMETER Tiles
  Zoom-16 tiles as x_y, comma separated; each needs naip1k-x-y.jpg in the map cache.
.PARAMETER Crops
  Folder for the side-by-side crops (empty: none).
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\ground-upscale.ps1 -Tiles 17745_24794,17746_24794 -Crops D:\osds-youtube\work\4.3\ground
#>
param(
    [Parameter(Mandatory)][string]$Tiles,
    [string]$Crops = '',
    [string]$EngineDir = $(if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.8' }),
    [int]$TimeoutMinutes = 20
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
$Root = Split-Path -Parent $PSScriptRoot
$Editor = Join-Path $EngineDir 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
if (-not (Test-Path $Editor)) { Write-Host "ERROR no Unreal Editor at $Editor"; exit 2 }
$LogDir = Join-Path $Root 'Saved\Logs'
New-Item -ItemType Directory -Force $LogDir | Out-Null
$Log = Join-Path $LogDir 'ground-upscale.log'

& powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'gpu-wait.ps1') -Me ground-upscale -TimeoutMinutes 120
if ($LASTEXITCODE -ne 0) { Write-Host 'ERROR the GPU stayed busy'; exit 3 }
if (-not (Enter-EditorLock -GpuTest -TimeoutMinutes 120 -Why 'ground-upscale: timing the ground pictures offline')) { Write-Host 'ERROR no GPU test lock'; exit 3 }
Set-GpuBusy -Purpose 'ground picture timing (commandlet)' -Minutes 15 -Holder 'ground-upscale'
try {
    $ArgLine = "`"$(Join-Path $Root 'OSDS.uproject')`" -run=OsdsGroundUpscale -Tiles=$Tiles -AllowCommandletRendering -unattended -nosplash -NoSound -NoLiveCoding -abslog=`"$Log`""
    if ($Crops) { $ArgLine += " -Crops=`"$Crops`"" }
    $P = Start-Process -FilePath $Editor -ArgumentList $ArgLine -PassThru -NoNewWindow
    if (-not $P.WaitForExit($TimeoutMinutes * 60 * 1000)) {
        Stop-ProcessTree -ProcessId $P.Id
        Write-Host "ERROR timed out after $TimeoutMinutes min (pid $($P.Id) stopped)"
    }
}
finally {
    Clear-GpuBusy -Holder 'ground-upscale'
    Exit-EditorLock
}
if (Test-Path $Log) { Select-String -Path $Log -Pattern 'LogOsdsGroundUpscaleRun|LogOsdsNeural' | ForEach-Object { $_.Line -replace '^.*?(LogOsds)', '$1' } | Select-Object -Last 40 }
Write-Host "Exit $($P.ExitCode). Log: $Log"
exit $P.ExitCode
