<#
.SYNOPSIS
  The local-only hook for Quixel Megascans from Fab: a git-ignored folder, nothing fetched by script.
.DESCRIPTION
  Megascans is free on Fab under the Fab Standard Licence, which allows it inside a shipped game
  but not redistribution as a standalone asset, so it never enters the public repository and never
  into a build that leaves this PC (Owner decision, #176; docs/research/materials/asset-sources.md).
  The Owner or a contributor adds what they want through the Fab library in the Epic launcher (or
  Quixel Bridge) and exports it into Content\ThirdParty\Megascans, which .gitignore covers and
  Config\DefaultGame.ini never cooks. This script only checks that arrangement and lists what is
  there; it makes no network request and downloads nothing.
  Exit 1 if the folder (or a file inside it) is tracked by git, or the never-cook rule is missing.
.PARAMETER Root
  The checkout.
#>
param([string]$Root = (Split-Path -Parent $PSScriptRoot))
$ErrorActionPreference = 'Stop'
$Rel = 'Content/ThirdParty/Megascans'
$Local = Join-Path $Root ($Rel.Replace('/', '\'))
$Bad = 0
$Tracked = @(git -C $Root ls-files -- $Rel)
if ($Tracked.Count -gt 0) { Write-Host "FAIL $($Tracked.Count) Megascans files are tracked by git (first: $($Tracked[0])); git rm --cached them"; $Bad++ }
git -C $Root check-ignore -q -- "$Rel/probe.uasset"
if ($LASTEXITCODE -ne 0) { Write-Host "FAIL .gitignore does not cover $Rel"; $Bad++ }
$Ini = Get-Content -Raw -LiteralPath (Join-Path $Root 'Config\DefaultGame.ini')
if ($Ini -notmatch [regex]::Escape('+DirectoriesToNeverCook=(Path="/Game/ThirdParty/Megascans")')) { Write-Host 'FAIL Config\DefaultGame.ini does not never-cook /Game/ThirdParty/Megascans'; $Bad++ }
if ($Bad -gt 0) { exit 1 }
if (Test-Path -LiteralPath $Local) {
    $Files = @(Get-ChildItem -LiteralPath $Local -Recurse -File)
    Write-Host ("Local Megascans: {0} files, {1:N0} MB in {2} (git-ignored, never cooked)" -f $Files.Count, (($Files | Measure-Object Length -Sum).Sum / 1MB), $Local)
} else {
    Write-Host "No local Megascans. To use some: add them to your Fab library, export them into $Local, and import in the editor. Nothing here is fetched by script."
}
