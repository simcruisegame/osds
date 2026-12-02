<#
.SYNOPSIS
  Fetch the CARLA art OSDS uses (CC-BY 4.0) into Content\Carla (not kept in git).
.DESCRIPTION
  Clones bitbucket.org/carla-simulator/carla-content (branch ue5-dev) shallow and without file
  contents, checks out only the folders OSDS uses, then fetches those files' contents from Git LFS.
  Run once per build PC before building or packaging. The selected folders take several GB.
  Anything listed in data\carla\skip.json (logos, adverts, assets made from another maker's
  textures, people) is not downloaded from LFS, and every file of it (any extension) is deleted from
  Content\Carla after the copy, so an older run's leftovers go too.
.PARAMETER VehicleSource
  Keep selected raw vehicles in the CARLA cache for export and debadging before importing them.
.PARAMETER ListFolders
  Print the source and game folder lists and the skip list without cloning or copying assets.
.PARAMETER Only
  Fetch just these game folders (for example Static/Rock); a trial run, or to add one folder.
.PARAMETER UseCacheAsIs
  Do not touch git: copy from a cache that already holds the files' real contents (a full mirror),
  and stop if any selected file is still an LFS pointer. The cache's sparse-checkout list is left alone.
#>
param(
    [string]$Cache = 'C:\sc\carla-content',
    [string]$Root = (Split-Path -Parent $PSScriptRoot),
    [ValidateSet('AudiTT', 'MiniCooper')][string[]]$VehicleSource = @(),
    [string[]]$Only = @(),
    [switch]$UseCacheAsIs,
    [switch]$ListFolders
)
$ErrorActionPreference = 'Stop'
# Folders OSDS places or needs, by what they hold. Every folder named here must be credited in
# licenses\CARLA.txt (scripts\check-asset-licenses.py checks that).
$GameFolders = @(
    # Signals, lights and signs (placed by OSDS's own rules).
    'Static/TrafficSign', 'Static/TrafficLight', 'Static/Signs', 'Static/StreetLight', 'Static/Pole',
    # Walls and buildings: facade materials, building parts and props, roofs.
    'Static/GenericMaterials/Facade', 'Static/Building/Props', 'Static/Building/Roofs',
    'Static/Wall', 'Static/Fence',
    # Plants: grass, bushes, flowers, leaves, trees and legacy trees.
    'Static/Vegetation/Grass', 'Static/Vegetation/Bushes', 'Static/Vegetation/PlantsAndFlowers',
    'Static/Vegetation/00_LegacyAssets/Bushes', 'Static/Vegetation/Leaves',
    'Static/Vegetation/Trees', 'Static/Vegetation/00_LegacyAssets/Trees',
    # Roadside: guardrails, rocks, kerbs and gutters, construction and farm props, rubbish bins, manholes.
    'Static/GuardRail', 'Static/Rock', 'Static/SideWalk/Curbs', 'Static/SideWalk/Gutters',
    'Static/Dynamic/Construction', 'Static/Dynamic/Farm',
    'Static/Dynamic/00_LegacyAssets/Trash', 'Static/Dynamic/00_LegacyAssets/Construction',
    'Static/Dynamic/00_LegacyAssets/Garden', 'Static/Road/ManholeCover',
    # The master materials, functions and textures the meshes above need to load.
    'Static/GenericMaterials/000_Masters', 'Static/GenericMaterials/00_MastersOpt',
    'Static/GenericMaterials/00_Functions', 'Static/GenericMaterials/00_Textures',
    'Static/GenericMaterials/FoliageMaterialAssets', 'Static/GenericMaterials/Gutters_Curbs',
    'Static/GenericMaterials/Roads',
    # Wear masks.
    'Static/FX/Decals/Road', 'Static/FX/Decals/Pavement', 'Static/FX/Decals/GroundDeformation',
    'Static/FX/Decals/LargeDecalsMaterials'
)
$SourceOnly = @(
    if ($VehicleSource.Count -gt 0) { 'Static/Car/GeneralMaterials' }
    foreach ($Vehicle in ($VehicleSource | Select-Object -Unique)) { "Static/Car/4Wheeled/$Vehicle" }
)
if ($Only.Count -gt 0) {
    foreach ($O in $Only) { if ($GameFolders -notcontains $O) { throw "-Only $O is not a game folder (see -ListFolders)" } }
    $GameFolders = @($GameFolders | Where-Object { $Only -contains $_ })
}
$Folders = $GameFolders + $SourceOnly
$SkipFile = Join-Path $Root 'data\carla\skip.json'
$SkipPaths = @((Get-Content -Raw -LiteralPath $SkipFile | ConvertFrom-Json).skip | ForEach-Object { $_.path })
if ($ListFolders) {
    [pscustomobject]@{ Game = $GameFolders; SourceOnly = $SourceOnly; Skip = $SkipPaths } | ConvertTo-Json
    return
}
# True when a file (a path under the cache) is on the skip list. A skip path matches itself (with or
# without an extension) and everything below it; one ending in * matches every path starting with the text before it.
function Test-Skipped([string]$Full, [string]$Base) {
    $Rel = $Full.Substring($Base.Length).TrimStart([char]92, [char]47).Replace([string][char]92, '/')
    $NoExt = $Rel -replace '\.[^./]*$', ''
    foreach ($S in $SkipPaths) {
        if ($S.EndsWith('*')) {
            if ($Rel.StartsWith($S.TrimEnd('*'), [StringComparison]::OrdinalIgnoreCase)) { return $true }
        } elseif ($NoExt -ieq $S -or $Rel -ieq $S -or $Rel.StartsWith("$S/", [StringComparison]::OrdinalIgnoreCase)) { return $true }
    }
    return $false
}
function Get-Pointers([string]$Base) {
    foreach ($F in $Folders) {
        $Dir = Join-Path $Base $F.Replace('/', '\')
        if (-not (Test-Path -LiteralPath $Dir)) { continue }
        Get-ChildItem -LiteralPath $Dir -Recurse -File | Where-Object {
            $_.Length -lt 300 -and -not (Test-Skipped $_.FullName $Base) -and
            (Get-Content -LiteralPath $_.FullName -TotalCount 1) -eq 'version https://git-lfs.github.com/spec/v1'
        }
    }
}
if ($UseCacheAsIs) {
    $Cache = (Resolve-Path -LiteralPath $Cache).Path
    $Left = @(Get-Pointers $Cache)
    if ($Left.Count -gt 0) { throw "$($Left.Count) selected files in $Cache are still LFS pointers (first: $($Left[0].FullName)); run without -UseCacheAsIs" }
} else {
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
        foreach ($Ptr in @(Get-Pointers $Cache)) {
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
}
$Dest = Join-Path $Root 'Content\Carla\Static'
foreach ($F in $GameFolders) {
    $To = Join-Path $Root ("Content\Carla\" + $F.Replace('/', '\'))
    New-Item -ItemType Directory -Force (Split-Path -Parent $To) | Out-Null
    robocopy (Join-Path $Cache $F.Replace('/', '\')) $To /E /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "CARLA copy failed for $F (Robocopy exit $LASTEXITCODE)" }
}
# Skip list, applied to the copy: deletes what an older run (or a folder copy above) brought in.
$Removed = 0
$CarlaRoot = Join-Path $Root 'Content\Carla'
if (Test-Path -LiteralPath $CarlaRoot) {
    foreach ($File in Get-ChildItem -LiteralPath $CarlaRoot -Recurse -File) {
        if (Test-Skipped $File.FullName $CarlaRoot) { Remove-Item -LiteralPath $File.FullName -Force; $Removed++ }
    }
}
Copy-Item (Join-Path $Cache 'LICENSE') (Join-Path $Root 'Content\Carla\LICENSE.txt') -Force
Write-Host "CARLA art in $Dest ($Removed skip-list files removed)"
if ($SourceOnly.Count -gt 0) { Write-Host "Raw vehicle source in $Cache. Export and debadge before importing into OSDS." }
