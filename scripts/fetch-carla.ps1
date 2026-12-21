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
  Fetch just these game folders (for example Static/Rock), and the single packages with Files; a
  trial run, or to add one folder.
.PARAMETER UseCacheAsIs
  Do not touch the cache's checkout: copy from a cache that already holds the files' real contents (a
  full mirror), and stop if any selected file is still an LFS pointer. A single package outside the
  cache's sparse checkout is read from its git objects and LFS store. The sparse-checkout list is left alone.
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
# Single packages (no extension; .uasset, .uexp and .ubulk come with each): the street furniture
# OsdsStreetProps draws (data/carla/props.json "furniture" entries) with their materials and maps,
# listed by scripts/carla-deps.py, and what CARLA's master material needs besides its folder: the
# weather parameter collection and the rain ripple map (without them the master does not compile and
# every model on it is drawn default grey). The rest of Static/Static (about 1 GB) is not fetched.
# Left out on purpose: T_FireHydrant_h, which the hydrant's own material names but OSDS's prop
# material never samples (the cook leaves it out and the material still cooks). T_busStop_Glow must
# stay although OSDS never samples it either: without it CARLA's master material crashes the cooker
# (array index out of bounds; tested 2026-12-06).
$GameFiles = @(
    'Static/Static/00_LegacyAssets/Materials/FireHydrant/M_FireHydrant',
    'Static/Static/00_LegacyAssets/Materials/FireHydrant/T_FireHydrant_d',
    'Static/Static/00_LegacyAssets/Materials/FireHydrant/T_FireHydrant_n',
    'Static/Static/00_LegacyAssets/Materials/FireHydrant/T_FireHydrant_orm',
    'Static/Static/00_LegacyAssets/Materials/Trashcans/MI_TrashCan_3',
    'Static/Static/00_LegacyAssets/Materials/Trashcans/T_TrashCan3_d',
    'Static/Static/00_LegacyAssets/Materials/Trashcans/T_TrashCan3_n',
    'Static/Static/00_LegacyAssets/Materials/Trashcans/T_TrashCan3_orm',
    'Static/Static/00_LegacyAssets/SM_FireHdrant',
    'Static/Static/Materials/Bench/Bench/MI_Bench_ATM',
    'Static/Static/Materials/Bench/Bench/T_AtmBench_d',
    'Static/Static/Materials/Bench/Bench/T_AtmBench_n',
    'Static/Static/Materials/Bench/Bench/T_AtmBench_orm',
    'Static/Static/Materials/Bollard/MI_Bollard_Grey',
    'Static/Static/Materials/Bollard/T_Bollard_Grey_d',
    'Static/Static/Materials/Bollard/T_Bollard_Grey_n',
    'Static/Static/Materials/Bollard/T_Bollard_Grey_orm',
    'Static/Static/Materials/BusStop/T_busStop_Glow',
    'Static/Static/SM_Bench01',
    'Static/Static/SM_Bollard_Grey',
    'Static/Static/SM_TrashCan03',
    'Static/Static/Town_C/Props/Material/ElectricBox/MI_ElectricBox05',
    'Static/Static/Town_C/Props/Material/ElectricBox/T_ElectricBox05_D',
    'Static/Static/Town_C/Props/Material/ElectricBox/T_ElectricBox05_N',
    'Static/Static/Town_C/Props/Material/ElectricBox/T_ElectricBox05_ORM',
    'Static/Static/Town_C/Props/SM_ElectricBox05',
    # The guard rail's own material (SM_Guardrail02; OSDS draws the rail in its own steel).
    'Static/GenericMaterials/00_LegacyMaterials/M_BasicMaterial',
    'Blueprints/Weather/Materials/WeatherMaterialParameters',
    'Static/FX/Particles/Rain/T_Rain_Ripples_n'
)
$SourceOnly = @(
    if ($VehicleSource.Count -gt 0) { 'Static/Car/GeneralMaterials' }
    foreach ($Vehicle in ($VehicleSource | Select-Object -Unique)) { "Static/Car/4Wheeled/$Vehicle" }
)
if ($Only.Count -gt 0) {
    foreach ($O in $Only) { if ($O -ne 'Files' -and $GameFolders -notcontains $O) { throw "-Only $O is not a game folder or Files (see -ListFolders)" } }
    $GameFolders = @($GameFolders | Where-Object { $Only -contains $_ })
    if ($Only -notcontains 'Files') { $GameFiles = @() }
}
$Folders = $GameFolders + $SourceOnly
$SkipFile = Join-Path $Root 'data\carla\skip.json'
$SkipPaths = @((Get-Content -Raw -LiteralPath $SkipFile | ConvertFrom-Json).skip | ForEach-Object { $_.path })
if ($ListFolders) {
    [pscustomobject]@{ Game = $GameFolders; Files = $GameFiles; SourceOnly = $SourceOnly; Skip = $SkipPaths } | ConvertTo-Json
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
# The checked-out files of $GameFiles in a checkout (each package's .uasset, .uexp and .ubulk that exist).
function Get-FileSet([string]$Base) {
    foreach ($P in $GameFiles) {
        foreach ($Ext in '.uasset', '.uexp', '.ubulk') {
            $Path = Join-Path $Base ($P.Replace('/', [string][char]92) + $Ext)
            if (Test-Path -LiteralPath $Path) { Get-Item -LiteralPath $Path }
        }
    }
}
# A package of $GameFiles the cache's working tree does not have (outside its sparse checkout): read
# from the cache's git objects and LFS store without touching its checkout (git cat-file, git lfs smudge).
function Copy-FromObjects([string]$Base, [string]$Package, [string]$ToRoot) {
    $Got = 0
    foreach ($Ext in '.uasset', '.uexp', '.ubulk') {
        $Rel = $Package + $Ext
        # Through cmd: under -ErrorAction Stop, Windows PowerShell turns git's "does not exist" on stderr into an error.
        cmd /c "git -C `"$Base`" cat-file -e `"HEAD:$Rel`" 2>nul"
        if ($LASTEXITCODE -ne 0) { continue }
        $To = Join-Path $ToRoot $Rel.Replace('/', [string][char]92)
        New-Item -ItemType Directory -Force (Split-Path -Parent $To) | Out-Null
        $Pointer = "$To.pointer"
        cmd /c "git -C `"$Base`" cat-file -p `"HEAD:$Rel`" > `"$Pointer`""
        if ($LASTEXITCODE -ne 0) { throw "CARLA read failed for $Rel" }
        $Download = Start-Process git -ArgumentList 'lfs', 'smudge', '--', $Rel -WorkingDirectory $Base -WindowStyle Hidden -Wait -PassThru -RedirectStandardInput $Pointer -RedirectStandardOutput $To
        Remove-Item -LiteralPath $Pointer
        if ($Download.ExitCode -ne 0 -or (Get-Item -LiteralPath $To).Length -lt 300) { throw "CARLA LFS download failed for $Rel" }
        $Got++
    }
    if ($Got -eq 0) { throw "CARLA has no $Package" }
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
    foreach ($F in (Get-FileSet $Base)) {
        if ($F.Length -lt 300 -and (Get-Content -LiteralPath $F.FullName -TotalCount 1) -eq 'version https://git-lfs.github.com/spec/v1') { $F }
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
        (@('/LICENSE') + ($Folders | ForEach-Object { "/$_/" }) + ($GameFiles | ForEach-Object { "/$_.*" })) | git -C $Cache sparse-checkout set --no-cone --stdin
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
foreach ($P in $GameFiles) {
    $From = Join-Path $Cache $P.Replace('/', [string][char]92)
    $Have = @(Get-ChildItem -Path "$From.*" -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in '.uasset', '.uexp', '.ubulk' })
    if ($Have.Count -gt 0) {
        foreach ($F in $Have) {
            $To = Join-Path $Root ("Content\Carla\" + $P.Replace('/', [string][char]92) + $F.Extension)
            New-Item -ItemType Directory -Force (Split-Path -Parent $To) | Out-Null
            Copy-Item -LiteralPath $F.FullName -Destination $To -Force
        }
    } elseif ($UseCacheAsIs) {
        Copy-FromObjects $Cache $P (Join-Path $Root 'Content\Carla')
    } else { throw "CARLA has no $P after the checkout" }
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
