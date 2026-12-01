<#
.SYNOPSIS
  Fetch the CARLA art OSDS uses (CC-BY 4.0) into Content\Carla (not kept in git).
.DESCRIPTION
  Clones bitbucket.org/carla-simulator/carla-content (branch ue5-dev) shallow and without file
  contents, checks out only the folders OSDS uses, then fetches those files' contents from Git LFS.
  Run once per build PC before building or packaging. The selected folders can take several GB.
.PARAMETER VehicleSource
  Keep selected raw vehicles in the CARLA cache for export and debadging before importing them.
.PARAMETER ListFolders
  Print the source and game folder lists without cloning or copying assets.
#>
param(
    [string]$Cache = 'C:\sc\carla-content',
    [string]$Root = (Split-Path -Parent $PSScriptRoot),
    [ValidateSet('AudiTT', 'MiniCooper')][string[]]$VehicleSource = @(),
    [switch]$ListFolders
)
$ErrorActionPreference = 'Stop'
$GameFolders = @(
    'Static/TrafficSign', 'Static/TrafficLight', 'Static/Signs', 'Static/StreetLight', 'Static/Pole',
    'Static/GenericMaterials/Facade', 'Static/Building/Props', 'Static/Building/Roofs',
    'Static/Vegetation/Grass', 'Static/Vegetation/Bushes', 'Static/Vegetation/PlantsAndFlowers',
    'Static/Vegetation/00_LegacyAssets/Bushes', 'Static/Vegetation/Leaves',
    'Static/FX/Decals/Road', 'Static/FX/Decals/Pavement', 'Static/FX/Decals/GroundDeformation',
    'Static/FX/Decals/LargeDecalsMaterials'
)
$SourceOnly = @(
    if ($VehicleSource.Count -gt 0) { 'Static/Car/GeneralMaterials' }
    foreach ($Vehicle in ($VehicleSource | Select-Object -Unique)) { "Static/Car/4Wheeled/$Vehicle" }
)
$Folders = $GameFolders + $SourceOnly
if ($ListFolders) {
    [pscustomobject]@{ Game = $GameFolders; SourceOnly = $SourceOnly } | ConvertTo-Json
    return
}
git lfs version | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'Git LFS is required to fetch CARLA art' }
$PreviousSkipSmudge = $env:GIT_LFS_SKIP_SMUDGE
try {
    $env:GIT_LFS_SKIP_SMUDGE = '1'
    if (-not (Test-Path (Join-Path $Cache '.git'))) {
        git clone --depth 1 --filter=blob:none --no-checkout --branch ue5-dev https://bitbucket.org/carla-simulator/carla-content.git $Cache
        if ($LASTEXITCODE -ne 0) { throw 'CARLA clone failed' }
    }
    $Cache = (Resolve-Path -LiteralPath $Cache).Path
    (@('/LICENSE') + ($Folders | ForEach-Object { "/$_/" })) | git -C $Cache sparse-checkout set --no-cone --stdin
    if ($LASTEXITCODE -ne 0) { throw 'CARLA sparse checkout setup failed' }
    git -C $Cache checkout -q ue5-dev
    if ($LASTEXITCODE -ne 0) { throw 'CARLA checkout failed' }
    $env:GIT_LFS_SKIP_SMUDGE = $null
    # Pointer files to their contents one by one (git lfs pull walks the whole tree in a partial clone).
    $Pointers = foreach ($F in $Folders) {
        Get-ChildItem -LiteralPath (Join-Path $Cache $F) -Recurse -File | Where-Object {
            $_.Length -lt 300 -and (Get-Content -LiteralPath $_.FullName -TotalCount 1) -eq 'version https://git-lfs.github.com/spec/v1'
        }
    }
    foreach ($Ptr in $Pointers) {
        $P = $Ptr.FullName
        $Temp = "$P.tmp"
        $SizeLine = Get-Content -LiteralPath $P | Where-Object { $_ -match '^size \d+$' }
        if (-not $SizeLine) { throw "Invalid CARLA LFS pointer in $P" }
        try {
            $Download = Start-Process git -ArgumentList 'lfs', 'smudge' -WorkingDirectory $Cache -WindowStyle Hidden -Wait -PassThru -RedirectStandardInput $P -RedirectStandardOutput $Temp
            if ($Download.ExitCode -ne 0 -or (Get-Item -LiteralPath $Temp).Length -ne [long]$SizeLine.Substring(5)) {
                throw "CARLA LFS download failed for $P"
            }
            Move-Item -Force -LiteralPath $Temp -Destination $P
        } finally {
            if (Test-Path -LiteralPath $Temp) { Remove-Item -LiteralPath $Temp }
        }
    }
} finally { $env:GIT_LFS_SKIP_SMUDGE = $PreviousSkipSmudge }
$Dest = Join-Path $Root 'Content\Carla\Static'
foreach ($F in $GameFolders) {
    $To = Join-Path $Root ("Content\Carla\" + $F.Replace('/', '\'))
    New-Item -ItemType Directory -Force (Split-Path -Parent $To) | Out-Null
    robocopy (Join-Path $Cache $F.Replace('/', '\')) $To /E /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "CARLA copy failed for $F (Robocopy exit $LASTEXITCODE)" }
}
Copy-Item (Join-Path $Cache 'LICENSE') (Join-Path $Root 'Content\Carla\LICENSE.txt') -Force
Write-Host "CARLA art in $Dest"
if ($SourceOnly.Count -gt 0) { Write-Host "Raw vehicle source in $Cache. Export and debadge before importing into OSDS." }
