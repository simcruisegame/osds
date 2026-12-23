<#
.SYNOPSIS
  Builds a complete Windows release in one step: Shipping package and zip, the map
  helper, the installer, SHA-256 checksums, and a smoke test of the packaged game.

.DESCRIPTION
  Follow docs\release\RELEASE-CHECKLIST.md; this script is its step 3.
  0. Stops unless a full test run (scripts\check.ps1, tier full, every OSDS test and the view check) passed on
     exactly this code: Saved\Checks\full-pass.txt names the commit. Later commits may change notes only (*.md,
     docs\), so set the version number before the full run. -NoTestProof goes on without it and says so loudly.
  1. scripts\package.ps1 -Configuration Shipping -Zip (it builds tools\atlas.exe from
     helper\atlas.mjs when Bun is installed), under the PC-wide editor lock.
  2. Checks the zip: no .pdb, no Saved folder, the helper inside.
  3. scripts\installer.ps1: Inno Setup 6 installer and SHA256SUMS.txt.
  4. Starts the packaged game with -OsdsShellSelfTest and needs exit code 0.
  Ends with "RELEASE PACKAGE OK" and exit code 0, or names the step that failed.
  The files are in Saved\Package. Publishing (tag, gh release) stays a manual step.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\release.ps1
  powershell -ExecutionPolicy Bypass -File scripts\release.ps1 -NoBuild   # installer, checksums and smoke test only
#>
param(
    [switch]$NoBuild,
    [switch]$SkipMaterials,
    # Release without a full test pass of this code.
    [switch]$NoTestProof,
    [string]$OutputDirectory,
    [int]$LockTimeoutMinutes = 120
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EditorLock.ps1')
. (Join-Path $PSScriptRoot 'ShippedModels.ps1')
. (Join-Path $PSScriptRoot 'CheckLib.ps1')
$Root = Split-Path -Parent $PSScriptRoot
# With -NoBuild the package is made already, so files changed since do not reach it; only the commits are compared.
$Unproven = Get-FullPassProblem $Root -CommitsOnly:$NoBuild
if ($Unproven -and $NoTestProof) { Write-Host "!!! NO TEST PROOF (-NoTestProof): $Unproven !!!" }
elseif ($Unproven) {
    Write-Host "RELEASE REFUSED: $Unproven"
    Write-Host 'Run "powershell -ExecutionPolicy Bypass -File scripts\check.ps1" (tier full, no other options) on this commit with nothing uncommitted.'
    exit 1
}
if ($NoBuild) { Write-Host 'NOTE (-NoBuild): the package was made earlier. This script cannot tell from which commit, so check that it is the tested one.' }
$Out = if ($OutputDirectory) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory) } else { Join-Path $Root 'Saved\Package' }
$Version = ((Get-Content (Join-Path $Root 'Config\DefaultGame.ini')) -match '^ProjectVersion=' | Select-Object -First 1).Split('=')[1]
$Zip = Join-Path $Out "OSDS-$Version-windows-x64.zip"
# The game itself, not the OSDS.exe launcher stub: the stub's exit code is not always
# the game's, and a Shipping game writes no log, so the self-test's exit code decides.
$Exe = Join-Path $Out 'Windows\OSDS\Binaries\Win64\OSDS-Win64-Shipping.exe'

if (-not $NoBuild) {
    if (-not (Enter-EditorLock -TimeoutMinutes $LockTimeoutMinutes -Why "release package of $Root")) { exit 1 }
    try {
        $PackageArgs = @('-Configuration', 'Shipping', '-Zip', '-OutputDirectory', $Out)
        if ($SkipMaterials) { $PackageArgs += '-SkipMaterials' }
        & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'package.ps1') @PackageArgs
        if ($LASTEXITCODE -ne 0) { Write-Host 'RELEASE FAILED: package'; exit 1 }
    }
    finally { Exit-EditorLock }
}

if (-not (Test-Path $Zip)) { Write-Host "RELEASE FAILED: no zip at $Zip"; exit 1 }
$Tar = Join-Path $env:SystemRoot 'System32\tar.exe'
$Listing = & $Tar -t -f $Zip
if ($Listing -match '\.pdb$') { Write-Host 'RELEASE FAILED: the zip has debug symbols'; exit 1 }
if ($Listing -match '^OSDS/Saved/') { Write-Host 'RELEASE FAILED: the zip has a Saved folder'; exit 1 }
# AI models: only the two cleared ones (scripts\ShippedModels.ps1); any other .onnx, or a Cityscapes file, fails.
$Unshippable = Get-UnshippableModels $Listing
if ($Unshippable.Count) { Write-Host "RELEASE FAILED: the zip has neural-network weights that may not be shipped: $($Unshippable -join ', ')"; exit 1 }
if (-not ($Listing -match 'OSDS/tools/atlas\.exe$')) { Write-Host 'RELEASE FAILED: the zip has no map helper (tools\atlas.exe)'; exit 1 }

& powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'installer.ps1') -OutputDirectory $Out
if ($LASTEXITCODE -ne 0) { Write-Host 'RELEASE FAILED: installer'; exit 1 }

Write-Host 'Smoke test: the packaged game self-test'
if (-not (Enter-EditorLock -TimeoutMinutes $LockTimeoutMinutes -Why "release smoke test of $Root")) { exit 1 }
try {
    $Game = Start-Process -FilePath $Exe -ArgumentList @('-OsdsShellSelfTest', '-OsdsGraphics=ultra', '-RenderOffScreen', '-ResX=1280', '-ResY=720', '-unattended') -PassThru
    if (-not $Game.WaitForExit(15 * 60000)) { Stop-ProcessTree -ProcessId $Game.Id; Write-Host 'RELEASE FAILED: smoke test timed out'; exit 1 }
    $Result = Join-Path $env:LOCALAPPDATA 'OSDS\Saved\SelfTest.txt'
    if (Test-Path $Result) { Write-Host (Get-Content $Result -Raw) }
    if ($Game.ExitCode -ne 0) { Write-Host "RELEASE FAILED: smoke test exit code $($Game.ExitCode)"; exit 1 }
}
finally { Exit-EditorLock }

Get-ChildItem $Out -File -Filter "OSDS-$Version*" | ForEach-Object { Write-Host ('{0}  {1:N1} MB' -f $_.Name, ($_.Length / 1MB)) }
Write-Host "RELEASE PACKAGE OK$(if ($Unproven) { ' (NOT PROVEN BY A FULL TEST RUN)' })"
exit 0
