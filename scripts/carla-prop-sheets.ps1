<#
.SYNOPSIS
  Contact sheets of the CARLA street props (street-props work): one picture per mesh, rendered
  in the Unreal Editor off screen, then one grid image per kind.

.DESCRIPTION
  Makes a throwaway Unreal project (-ProjectDir, outside the repository) whose Content\Carla is a
  junction to the CARLA content checkout (-CarlaContent, read only: nothing is saved there), with
  the OSDS renderer settings (Lumen, virtual shadow maps) and synchronous shader and texture
  compiling; render.py waits for shaders (AutomationLibrary.FinishLoadingBeforeScreenshot) before each picture. Then, under the PC-wide editor and GPU
  test locks, the GPU queue (gpu-wait.ps1 -Me world-props) and C:\aiwork\GPU-BUSY, it opens the
  editor with -RenderOffScreen and scripts\carla-prop-sheets\render.py, which writes
  <Out>\raw\<kind>\<mesh>.png and meta.json. scripts\carla-prop-sheets\compose.py makes the sheets.
  The kinds and meshes come from data\carla\prop-kinds.json (scripts\carla-prop-kinds.py).

.PARAMETER Kinds
  Only these kinds (default: every kind, unsorted included).
.PARAMETER Limit
  At most this many meshes per kind (a trial run).
.PARAMETER KindsFile
  Another list of kinds and meshes than data\carla\prop-kinds.json (the same shape), for example trees.
.PARAMETER NoCompose
  Render only.
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\carla-prop-sheets.ps1 -Kinds hydrant,bench -Limit 2
#>
param(
    [string[]]$Kinds = @(),
    [int]$Limit = 0,
    [string]$Out = 'C:\aiwork\world-props\sheets',
    [string]$ProjectDir = 'C:\aiwork\world-props\render-proj',
    [string]$CarlaContent = 'D:\sc\carla-content',
    [string]$KindsFile = '',
    [string]$EngineDir = $(if ($env:UE_ROOT) { $env:UE_ROOT } else { 'C:\Program Files\Epic Games\UE_5.8' }),
    [int]$Px = 1024,
    [int]$WarmFrames = 45,
    [double]$SunLux = 6.0,
    [double]$SkyIntensity = 3.0,
    [double]$ExposureBias = 0.0,
    [int]$TimeoutMinutes = 180,
    [switch]$NoCompose
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
$Root = Split-Path -Parent $PSScriptRoot
$Editor = Join-Path $EngineDir 'Engine\Binaries\Win64\UnrealEditor.exe'
if (-not (Test-Path $Editor)) { Write-Host "No Unreal Editor at $Editor"; exit 2 }
if (-not (Test-Path (Join-Path $CarlaContent 'Static'))) { Write-Host "No CARLA content at $CarlaContent"; exit 2 }

# The throwaway project.
New-Item -ItemType Directory -Force (Join-Path $ProjectDir 'Config'), (Join-Path $ProjectDir 'Content') | Out-Null
@'
{
  "FileVersion": 3,
  "EngineAssociation": "5.8",
  "Category": "",
  "Description": "OSDS throwaway project for CARLA prop contact sheets (scripts/carla-prop-sheets.ps1)",
  "Plugins": [
    { "Name": "PythonScriptPlugin", "Enabled": true },
    { "Name": "EditorScriptingUtilities", "Enabled": true }
  ]
}
'@ | Set-Content -Encoding utf8 (Join-Path $ProjectDir 'PropSheets.uproject')
$Ini = Get-Content -Raw (Join-Path $Root 'Config\DefaultEngine.ini')
$Renderer = [regex]::Match($Ini, '(?s)\[/Script/Engine\.RendererSettings\].*?(?=\r?\n\[)').Value
@"
[/Script/EngineSettings.GameMapsSettings]
EditorStartupMap=/Engine/Maps/Entry.Entry
GameDefaultMap=/Engine/Maps/Entry.Entry

$Renderer

[SystemSettings]
r.EyeAdaptation.CachedLightingPreExposure=7.5
Editor.AsyncTextureCompilation=0
Editor.AsyncStaticMeshCompilation=0
"@ | Set-Content -Encoding utf8 (Join-Path $ProjectDir 'Config\DefaultEngine.ini')
# Content\Carla mirrors the checkout with junctions, plus a few files the sparse checkout leaves out
# that the CARLA master materials need to compile (the weather parameter collection, the rain
# ripple normal map), taken from the clone's git objects and its Git LFS store. Nothing is written into the checkout.
$Overlay = @('Blueprints/Weather/Materials/WeatherMaterialParameters.uasset', 'Static/FX/Particles/Rain/T_Rain_Ripples_n.uasset')
function Remove-Link([string]$Path) {
    # A junction or a mirror folder of junctions: remove the links only, never what they point to.
    $I = Get-Item -LiteralPath $Path -Force
    if ($I.Attributes -band [IO.FileAttributes]::ReparsePoint) { cmd /c rmdir "$Path" | Out-Null; return }
    if ($I.PSIsContainer) { Get-ChildItem -LiteralPath $Path -Force | ForEach-Object { Remove-Link $_.FullName }; cmd /c rmdir "$Path" | Out-Null }
    else { Remove-Item -LiteralPath $Path -Force }
}
function New-Mirror([string]$Src, [string]$Dst, [string[]]$Need) {
    New-Item -ItemType Directory -Force $Dst | Out-Null
    $Here = @{}
    foreach ($N in $Need) { $Head = $N.Split('/')[0]; if (-not $Here[$Head]) { $Here[$Head] = @() }; $Here[$Head] += , ($N.Substring($Head.Length).TrimStart('/')) }
    if (Test-Path -LiteralPath $Src) {
        foreach ($C in Get-ChildItem -LiteralPath $Src -Force) {
            if ($C.Name -eq '.git') { continue }
            $T = Join-Path $Dst $C.Name
            if ($Here.ContainsKey($C.Name) -and $C.PSIsContainer) { New-Mirror $C.FullName $T @($Here[$C.Name] | Where-Object { $_ }); $Here.Remove($C.Name) }
            elseif ($C.PSIsContainer) { New-Item -ItemType Junction -Path $T -Target $C.FullName | Out-Null }
            else { Copy-Item -LiteralPath $C.FullName $T }
        }
    }
    foreach ($K in @($Here.Keys)) {
        foreach ($Rest in $Here[$K]) {
            if ($Rest) { New-Mirror (Join-Path $Src $K) (Join-Path $Dst $K) @($Rest) }
        }
    }
}
$Link = Join-Path $ProjectDir 'Content\Carla'
if (Test-Path -LiteralPath $Link) { Remove-Link $Link }
New-Mirror $CarlaContent $Link @()
foreach ($F in $Overlay) {
    # The game's own Content\Carla has them already.
    if (Test-Path -LiteralPath (Join-Path $CarlaContent $F)) { continue }
    $Dst = Join-Path $Link ($F.Replace('/', [IO.Path]::DirectorySeparatorChar))
    $Parts = $F.Split('/')
    $Cur = $Link; $SrcCur = $CarlaContent
    for ($i = 0; $i -lt $Parts.Count - 1; $i++) {
        $Cur = Join-Path $Cur $Parts[$i]; $SrcCur = Join-Path $SrcCur $Parts[$i]
        $It = Get-Item -LiteralPath $Cur -Force -ErrorAction SilentlyContinue
        if ($It -and ($It.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            # Turn this junction into a real folder of junctions, so a file can be added beside them.
            cmd /c rmdir "$Cur" | Out-Null
            New-Mirror $SrcCur $Cur @()
        }
        elseif (-not $It) { New-Item -ItemType Directory -Force $Cur | Out-Null }
    }
    # The blob is a Git LFS pointer: smudge it (downloads the file from CARLA's LFS store, CC BY 4.0).
    cmd /c "git -C `"$CarlaContent`" cat-file blob HEAD:$F | git -C `"$CarlaContent`" lfs smudge `"$F`" > `"$Dst`""
    Write-Host "Overlay: $F ($((Get-Item $Dst).Length) bytes)"
}

# The job. (-File passes "a,b" as one string.)
$Kinds = @($Kinds | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$KindsJson = Get-Content -Raw $(if ($KindsFile) { $KindsFile } else { Join-Path $Root 'data\carla\prop-kinds.json' }) | ConvertFrom-Json
$Job = [ordered]@{ out = (Join-Path $Out 'raw'); kinds = [ordered]@{}; warm_frames = $WarmFrames; sun_lux = $SunLux; sky_intensity = $SkyIntensity; exposure_bias = $ExposureBias; boxes = @('hydrant', 'bench', 'mailbox', 'post_box', 'bin', 'bollard', 'bus_stop') }
foreach ($P in $KindsJson.kinds.PSObject.Properties) {
    if ($Kinds.Count -and -not ($Kinds -contains $P.Name)) { continue }
    $Paths = @($P.Value | ForEach-Object { $_.path } | Select-Object -Unique)
    if ($Limit -gt 0) { $Paths = @($Paths | Select-Object -First $Limit) }
    $Job.kinds[$P.Name] = $Paths
}
New-Item -ItemType Directory -Force $Job.out | Out-Null
$JobFile = Join-Path $Out 'job.json'
$Job | ConvertTo-Json -Depth 5 | Set-Content -Encoding utf8 $JobFile
Remove-Item (Join-Path $Job.out 'DONE') -ErrorAction SilentlyContinue
Write-Host "$(($Job.kinds.Values | ForEach-Object { $_.Count } | Measure-Object -Sum).Sum) meshes in $($Job.kinds.Count) kinds."

# Locks: the GPU queue, then the GPU test and editor locks, and the GPU-BUSY note for other lanes.
& powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'gpu-wait.ps1') -Me world-props -TimeoutMinutes 120
if ($LASTEXITCODE -ne 0) { exit 3 }
if (-not (Enter-EditorLock -GpuTest -TimeoutMinutes 120 -Why 'world-props: CARLA prop contact sheets')) { exit 3 }
Set-GpuBusy -Purpose 'CARLA prop contact sheets (editor off screen)' -Minutes 60 -Holder 'world-props'
try {
    $env:OSDS_SHEET_JOB = $JobFile
    $env:OSDS_SHEET_PX = "$Px"
    $Log = Join-Path $Out 'editor.log'
    $Script = Join-Path $PSScriptRoot 'carla-prop-sheets\render.py'
    # Started from Content\Python\init_unreal.py: -ExecutePythonScript asks the editor to quit as soon as
    # the script returns, before the per-frame callbacks have rendered anything.
    New-Item -ItemType Directory -Force (Join-Path $ProjectDir 'Content\Python') | Out-Null
    "import os, runpy`nif os.environ.get('OSDS_SHEET_JOB'):`n    runpy.run_path(r'$Script', run_name='osds_sheet')" | Set-Content -Encoding ascii (Join-Path $ProjectDir 'Content\Python\init_unreal.py')
    $ArgLine = "`"$(Join-Path $ProjectDir 'PropSheets.uproject')`" -RenderOffScreen -unattended -NoLiveCoding -nosplash -NoSound -log -abslog=`"$Log`""
    $P = Start-Process -FilePath $Editor -ArgumentList $ArgLine -PassThru
    if (-not $P.WaitForExit($TimeoutMinutes * 60 * 1000)) {
        Stop-ProcessTree -ProcessId $P.Id
        Write-Host "TIMED OUT after $TimeoutMinutes min (pid $($P.Id) stopped)."
    }
    Write-Host "Editor exit $($P.ExitCode); DONE marker: $(Test-Path (Join-Path $Job.out 'DONE'))"
}
finally {
    Clear-GpuBusy -Holder 'world-props'
    Exit-EditorLock
}
if (-not $NoCompose) { & python (Join-Path $PSScriptRoot 'carla-prop-sheets\compose.py') --raw $Job.out --out $Out }
