<#
.SYNOPSIS
  Builds the Windows installer from the Shipping package and writes SHA-256 checksums.

.DESCRIPTION
  Run scripts\package.ps1 -Configuration Shipping -Zip first. This script reads the
  package in Saved\Package\Windows, compiles packaging\windows\osds.iss with
  Inno Setup 6 (ISCC.exe; install it with
  `winget install --id JRSoftware.InnoSetup -e --scope user`) into
  Saved\Package\OSDS-<ProjectVersion>-windows-x64-setup.exe, and writes
  Saved\Package\OSDS-<ProjectVersion>-SHA256SUMS.txt for the installer and the zip.

.PARAMETER Light
  Also build the Light installer (OSDS-<ProjectVersion>-windows-x64-light-setup.exe): the same package
  without chunk 1 (pakchunk1-*, the asset map's Full-tier models; docs/asset-map.md).

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\installer.ps1 -Light
#>
param(
    [switch]$Light,
    [string]$Iscc = '',
    [string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Out = if ($OutputDirectory) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory) } else { Join-Path $Root 'Saved\Package' }
$Source = Join-Path $Out 'Windows'
if (-not (Test-Path (Join-Path $Source 'OSDS.exe'))) { throw "No package at $Source (run scripts\package.ps1 -Configuration Shipping -Zip)" }
if (-not $Iscc) {
    $Iscc = @(
        (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'),
        (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe'),
        (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe')
    ) | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $Iscc) { throw 'Inno Setup 6 is not installed (winget install --id JRSoftware.InnoSetup -e --scope user)' }

$Version = ((Get-Content (Join-Path $Root 'Config\DefaultGame.ini')) -match '^ProjectVersion=' | Select-Object -First 1).Split('=')[1]
# Windows file versions are numeric: 2.0.0-preview.1 -> 2.0.0.
$Numeric = ($Version -split '-')[0]
$Script = Join-Path $Root 'packaging\windows\osds.iss'

# A clean Windows has neither the Visual C++ runtime nor GameInput; the installer runs
# Microsoft's installers for them from the package (scripts\package.ps1 copies them in).
$Redist = Join-Path $Source 'Engine\Extras\Redist\en-us'
foreach ($Name in 'vc_redist.x64.exe', 'GameInputRedist.msi') {
    $File = Join-Path $Redist $Name
    if (-not (Test-Path $File)) { throw "No $File in the package: a clean PC could not start the game (run scripts\package.ps1 again)" }
    if ((Get-AuthenticodeSignature $File).Status -ne 'Valid') { throw "$File has no valid signature" }
}
# The installer replaces a runtime older than the packaged one.
$Vc = (Get-Item (Join-Path $Redist 'vc_redist.x64.exe')).VersionInfo
Write-Host "Inno Setup: OSDS $Version from $Source (Visual C++ runtime $($Vc.FileMajorPart).$($Vc.FileMinorPart).$($Vc.FileBuildPart))"
& $Iscc "/DAppVersion=$Version" "/DNumericVersion=$Numeric" "/DSourceDir=$Source" "/DOutputDir=$Out" `
    "/DVcMajor=$($Vc.FileMajorPart)" "/DVcMinor=$($Vc.FileMinorPart)" "/DVcBuild=$($Vc.FileBuildPart)" /Qp $Script
if ($LASTEXITCODE -ne 0) { throw "ISCC failed ($LASTEXITCODE)" }
$Setup = Join-Path $Out "OSDS-$Version-windows-x64-setup.exe"
if (-not (Test-Path $Setup)) { throw "No installer at $Setup" }
$Setups = @($Setup)
if ($Light) {
    & $Iscc "/DAppVersion=$Version" "/DNumericVersion=$Numeric" "/DSourceDir=$Source" "/DOutputDir=$Out" `
        "/DVcMajor=$($Vc.FileMajorPart)" "/DVcMinor=$($Vc.FileMinorPart)" "/DVcBuild=$($Vc.FileBuildPart)" `
        "/DEdition=-light" "/DExtraExcludes=,pakchunk1-*" /Qp $Script
    if ($LASTEXITCODE -ne 0) { throw "ISCC failed for the Light installer ($LASTEXITCODE)" }
    $LightSetup = Join-Path $Out "OSDS-$Version-windows-x64-light-setup.exe"
    if (-not (Test-Path $LightSetup)) { throw "No installer at $LightSetup" }
    $Setups += $LightSetup
}

$Sums = Join-Path $Out "OSDS-$Version-SHA256SUMS.txt"
$Files = @($Setups + @((Join-Path $Out "OSDS-$Version-windows-x64.zip"), (Join-Path $Out "OSDS-$Version-windows-x64-light.zip"))) | Where-Object { Test-Path $_ }
$Lines = foreach ($F in $Files) { '{0}  {1}' -f (Get-FileHash -Algorithm SHA256 $F).Hash.ToLower(), (Split-Path -Leaf $F) }
Set-Content -Path $Sums -Value $Lines -Encoding ascii
foreach ($F in $Files) { Write-Host ('{0}  {1:N0} MB' -f (Split-Path -Leaf $F), ((Get-Item $F).Length / 1MB)) }
Write-Host "CHECKSUMS: $Sums"
Write-Host 'NEXT: scripts\sign-update.ps1 -Setup <setup> -Notes <release notes>, or players cannot update from the game'
