<#
.SYNOPSIS
  Builds and runs the check of the in-game update's Windows part (no Unreal, no installer).
.PARAMETER Net
  Also download the 194-byte checksum file of release 4.3.0 from GitHub.
#>
param([switch]$Net)
$ErrorActionPreference = 'Stop'
$Where = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $Where) { throw 'No Visual C++ build tools' }
$Source = Resolve-Path (Join-Path $PSScriptRoot '..\..\Source\OSDS\Private\Gameplay')
$Out = Join-Path ([IO.Path]::GetTempPath()) "osds-update-check-build-$PID"
New-Item -ItemType Directory $Out | Out-Null
try {
    $Build = Join-Path $Out 'build.cmd'
    Set-Content $Build -Encoding ascii -Value @"
@call "$Where\VC\Auxiliary\Build\vcvars64.bat" >nul
cl /nologo /std:c++20 /EHsc /W4 /WX /w44456 /w44457 /w44458 /w44459 /I"$Source" /Fo"$Out\\" /Fe"$Out\update-check.exe" "$PSScriptRoot\main.cpp" "$Source\OsdsUpdateWin.cpp" winhttp.lib bcrypt.lib advapi32.lib
"@
    & cmd /c $Build
    if ($LASTEXITCODE -ne 0) { throw 'The check did not compile' }
    # The release's script signs a small file with a key of this run only; the game's code must take it.
    $Small = Join-Path $Out 'OSDS-4.5.0-windows-x64-setup.exe'
    [IO.File]::WriteAllText($Small, 'abc')
    $Notes = Join-Path $Out 'notes.md'
    [IO.File]::WriteAllText($Notes, "# Notes`n")
    $Signed = & (Join-Path $PSScriptRoot '..\..\scripts\sign-update.ps1') -Test -Setup $Small -Notes $Notes
    if ($Signed.Count -ne 2 -or -not [IO.File]::ReadAllText($Notes).Contains($Signed[1])) { throw 'The signing script gave no signature' }
    & "$Out\update-check.exe" signed $Signed[0] $Signed[1]
    if ($LASTEXITCODE -ne 0) { throw 'The signature check failed' }
    if ($Net) { & "$Out\update-check.exe" net } else { & "$Out\update-check.exe" }
    if ($LASTEXITCODE -ne 0) { throw 'The check failed' }
}
finally { Remove-Item -Recurse -Force $Out }
