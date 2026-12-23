<#
.SYNOPSIS
  Signs a setup for the in-game update (Source/OSDS/Private/Gameplay/OsdsUpdate.cpp).

.DESCRIPTION
  The game starts a downloaded setup only when the release's text on GitHub has the project's signature
  over its version, file name, size and SHA-256. The private key is in the key store of the Windows user
  who makes the releases, and it cannot be copied out. Never put a key on GitHub or in a workflow there.

  Once:              scripts\sign-update.ps1 -NewKey
                     It makes the key and writes its public half to OsdsUpdateKey.h. Commit that file
                     before the release is built.
  For each release:  scripts\sign-update.ps1 -Setup <setup.exe>[,<light setup.exe>] -Notes <release notes.md>
                     Sign the file that installer.ps1 made on this PC, not one downloaded from GitHub.

  When the key is lost (a new PC), make a new one. Copies that players already have then offer only
  the download page, and their players update by hand once.

.PARAMETER Notes
  Put the signature lines at the end of this file. A browser does not show them.
.PARAMETER Test
  Sign with a key that lives only in this run, and print it. For lab\update-check.
#>
param([switch]$NewKey, [string[]]$Setup, [string]$Notes, [switch]$Test)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Core
$KeyName = 'OSDS update signing'
$Header = Join-Path (Split-Path -Parent $PSScriptRoot) 'Source\OSDS\Private\Gameplay\OsdsUpdateKey.h'
$Utf8 = New-Object Text.UTF8Encoding $false
$P256 = [Security.Cryptography.CngAlgorithm]::ECDsaP256
function ConvertTo-Hex([byte[]]$Bytes) { -join ($Bytes | ForEach-Object { $_.ToString('x2') }) }
# The blob has a head of 8 bytes, then X and Y.
function Get-PublicHex($Key) { ConvertTo-Hex ($Key.Export([Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob)[8..71]) }

if ($NewKey) {
    if ([Security.Cryptography.CngKey]::Exists($KeyName)) { throw "This user already has the key '$KeyName'" }
    $Text = [IO.File]::ReadAllText($Header)
    if ($Text -notmatch 'OsdsUpdateKeyHex\[\] = "[0-9a-f]*";') { throw "No key line in $Header" }
    $Key = [Security.Cryptography.CngKey]::Create($P256, $KeyName)
    [IO.File]::WriteAllText($Header, ($Text -replace 'OsdsUpdateKeyHex\[\] = "[0-9a-f]*";', "OsdsUpdateKeyHex[] = `"$(Get-PublicHex $Key)`";"), $Utf8)
    Write-Host "The key is made. Commit $Header before you build the release."
}
if (-not $Setup) { return }
if ($Test) { $Key = [Security.Cryptography.CngKey]::Create($P256) }
else {
    if (-not [Security.Cryptography.CngKey]::Exists($KeyName)) { throw "This user does not have the key '$KeyName' (scripts\sign-update.ps1 -NewKey)" }
    $Key = [Security.Cryptography.CngKey]::Open($KeyName)
    if (-not [IO.File]::ReadAllText($Header).Contains((Get-PublicHex $Key))) { throw "The key in $Header is another one: the game would refuse this signature" }
}
$Signer = New-Object Security.Cryptography.ECDsaCng $Key
$Signer.HashAlgorithm = [Security.Cryptography.CngAlgorithm]::Sha256
$Lines = foreach ($File in $Setup) {
    $Item = Get-Item -LiteralPath $File
    if ($Item.Name -cnotmatch '^OSDS-(\d+(\.\d+){1,3})-windows-x64(-light)?-setup\.exe$') { throw "$($Item.Name) is not the name of a setup that the game takes" }
    $Sha = (Get-FileHash -Algorithm SHA256 -LiteralPath $Item.FullName).Hash.ToLower()
    # The same text as OsdsUpdate::SignedText.
    $Signed = "OSDS update 1`n$($Matches[1])`n$($Item.Name)`n$($Item.Length)`n$Sha`n"
    '<!-- osds-update-signature {0} {1} -->' -f $Item.Name, (ConvertTo-Hex $Signer.SignData([Text.Encoding]::ASCII.GetBytes($Signed)))
}
if ($Notes) {
    $Path = (Resolve-Path -LiteralPath $Notes).ProviderPath
    $Old = [IO.File]::ReadAllText($Path) -replace '(?m)^<!-- osds-update-signature .*-->\r?\n?', ''
    [IO.File]::WriteAllText($Path, $Old.TrimEnd() + "`n`n" + ($Lines -join "`n") + "`n", $Utf8)
}
if ($Test) { Get-PublicHex $Key }
$Lines
