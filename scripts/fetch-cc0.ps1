<#
.SYNOPSIS
  Fetch CC0 texture sets from Poly Haven and ambientCG by id into data\art\cc0 (not kept in git).
.DESCRIPTION
  Reads the ids from data\knowledge\texture-manifest.json (what Material knowledge refers to) and
  data\assets\cc0-extras.json (high-value extras: asphalt, concrete, brick, plaster, gravel, soil,
  grass, bark, rust, moss, stains). Poly Haven comes through its API (https://api.polyhaven.com,
  /files/<id>), ambientCG through its v2 API (full_json with downloadData); neither site is scraped.
  Each request sends a User-Agent that names the tool and the project's public repository and
  nothing about the person running it (Poly Haven's terms ask for a unique one).
  data\assets\cc0-manifest.json records, per set, the provider, id, licence (CC0-1.0), page,
  resolution and every file's size, SHA-256 (and the MD5 Poly Haven publishes). A fetch stops with
  an error on an id that does not exist, so a bad id is never skipped silently (issue #160).
  CC0 asks for no credit; Credits.txt carries one anyway. A live API call at run time would need
  "Powered by Poly Haven" (API terms 2.5): this script runs at build time only.
.PARAMETER Resolution
  1k (default), 2k or 4k. ambientCG's 1K-JPG, 2K-JPG or 4K-JPG zips; Poly Haven's jpg maps.
.PARAMETER Validate
  Ask the APIs whether every id exists and write nothing; fails on a missing id.
.PARAMETER Only
  Fetch just these ids (for example polyhaven:asphalt_06 ambientcg:Asphalt031).
#>
param(
    [string]$Root = (Split-Path -Parent $PSScriptRoot),
    [ValidateSet('1k', '2k', '4k')][string]$Resolution = '1k',
    [string[]]$Only = @(),
    [switch]$Validate
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$UserAgent = 'OSDS-asset-fetch/1.0 (+https://github.com/simcruisegame/osds)'
$OutRoot = Join-Path $Root 'data\art\cc0'
$ManifestPath = Join-Path $Root 'data\assets\cc0-manifest.json'
$Texture = Get-Content -Raw -LiteralPath (Join-Path $Root 'data\knowledge\texture-manifest.json') | ConvertFrom-Json
$Extras = Get-Content -Raw -LiteralPath (Join-Path $Root 'data\assets\cc0-extras.json') | ConvertFrom-Json
$Want = [ordered]@{
    polyhaven = @(@($Texture.polyhaven) + @($Extras.polyhaven.id) | Where-Object { $_ } | Sort-Object -Unique)
    ambientcg = @(@($Texture.ambientcg) + @($Extras.ambientcg.id) | Where-Object { $_ } | Sort-Object -Unique)
}
if ($Only.Count -gt 0) {
    foreach ($O in $Only) {
        $Provider, $Id = $O -split ':', 2
        if (-not $Want.Contains($Provider) -or $Want[$Provider] -notcontains $Id) { throw "-Only $O is not in the wanted lists" }
    }
    foreach ($Provider in @($Want.Keys)) { $Want[$Provider] = @($Want[$Provider] | Where-Object { $Only -contains "${Provider}:$_" }) }
}
$Manifest = @{}
if (Test-Path -LiteralPath $ManifestPath) {
    foreach ($E in (Get-Content -Raw -LiteralPath $ManifestPath | ConvertFrom-Json).assets) { $Manifest["$($E.provider):$($E.id)"] = $E }
}
$Today = (Get-Date).ToString('yyyy-MM-dd')

function Invoke-Api([string]$Url) {
    Start-Sleep -Milliseconds 150
    try { return Invoke-RestMethod -Uri $Url -UserAgent $UserAgent -UseBasicParsing }
    catch {
        if ($_.Exception.Response -and [int]$_.Exception.Response.StatusCode -eq 404) { return $null }
        throw
    }
}
function Save-File([string]$Url, [string]$To, [string]$Md5 = '') {
    # Under a temporary name until it is whole: a cut-off or wrong download never looks like the file.
    $Part = "$To.part"
    New-Item -ItemType Directory -Force (Split-Path -Parent $To) | Out-Null
    Start-Sleep -Milliseconds 150
    try {
        Invoke-WebRequest -Uri $Url -UserAgent $UserAgent -UseBasicParsing -OutFile $Part
        if ($Md5 -and (Get-FileHash -LiteralPath $Part -Algorithm MD5).Hash -ne $Md5) { throw "MD5 mismatch for $Url" }
        Move-Item -LiteralPath $Part -Destination $To -Force
    } finally { if (Test-Path -LiteralPath $Part) { Remove-Item -LiteralPath $Part -Force } }
}
function Get-FileRecord([string]$Path, [string]$Dir, $Md5) {
    $Item = Get-Item -LiteralPath $Path
    $Rec = [ordered]@{ name = $Item.FullName.Substring($Dir.Length).TrimStart('\').Replace('\', '/'); bytes = $Item.Length
        sha256 = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLower() }
    if ($Md5) { $Rec['md5'] = $Md5 }
    return $Rec
}

$Missing = @()
$Done = 0
# Poly Haven: /files/<id> lists every map by resolution and format with the file's MD5.
$PolyMaps = @('Diffuse', 'nor_gl', 'Rough', 'AO', 'Displacement')
foreach ($Id in $Want.polyhaven) {
    $Files = Invoke-Api "https://api.polyhaven.com/files/$Id"
    if (-not $Files) { $Missing += "polyhaven:$Id"; continue }
    if ($Validate) { continue }
    $Dir = Join-Path $OutRoot "polyhaven\$Id"
    $Records = @()
    foreach ($Map in $PolyMaps) {
        $Entry = $Files.$Map
        if (-not $Entry) { continue }
        $Pick = $Entry.$Resolution
        if (-not $Pick) { continue }
        $File = if ($Pick.jpg) { $Pick.jpg } elseif ($Pick.png) { $Pick.png } else { $null }
        if (-not $File) { continue }
        $Name = [System.IO.Path]::GetFileName(([uri]$File.url).LocalPath)
        $To = Join-Path $Dir $Name
        if (-not (Test-Path -LiteralPath $To) -or (Get-FileHash -LiteralPath $To -Algorithm MD5).Hash.ToLower() -ne $File.md5) {
            Save-File $File.url $To $File.md5
        }
        $Records += Get-FileRecord $To $Dir $File.md5
    }
    if ($Records.Count -eq 0) { throw "polyhaven:$Id has no $Resolution maps" }
    $Fetched = if ($Manifest["polyhaven:$Id"]) { $Manifest["polyhaven:$Id"].fetched } else { $Today }
    $Manifest["polyhaven:$Id"] = [pscustomobject][ordered]@{ provider = 'polyhaven'; id = $Id; licence = 'CC0-1.0'
        page = "https://polyhaven.com/a/$Id"; api = "https://api.polyhaven.com/files/$Id"; resolution = $Resolution; fetched = $Fetched; files = $Records }
    $Done++
}
# ambientCG: full_json with downloadData lists each zip (for example Bricks077_1K-JPG.zip).
Add-Type -AssemblyName System.IO.Compression.FileSystem
$AcgKeep = '_(Color|NormalGL|Roughness|AmbientOcclusion|Displacement|Metalness|Opacity)\.(jpg|png)$'
foreach ($Id in $Want.ambientcg) {
    $Json = Invoke-Api "https://ambientcg.com/api/v2/full_json?id=$Id&include=downloadData"
    $Asset = if ($Json) { $Json.foundAssets | Where-Object { $_.assetId -ceq $Id } | Select-Object -First 1 } else { $null }
    if (-not $Asset) { $Missing += "ambientcg:$Id"; continue }
    if ($Validate) { continue }
    $Attribute = "$($Resolution.ToUpper())-JPG"
    $Zip = $Asset.downloadFolders.default.downloadFiletypeCategories.zip.downloads | Where-Object { $_.attribute -eq $Attribute } | Select-Object -First 1
    if (-not $Zip) { throw "ambientcg:$Id has no $Attribute zip" }
    $Dir = Join-Path $OutRoot "ambientcg\$Id"
    $Known = $Manifest["ambientcg:$Id"]
    # Already here only when every file the manifest lists exists with the recorded SHA-256 (an interrupted extraction is fetched again).
    $Have = [bool]$Known -and $Known.resolution -eq $Resolution -and -not @($Known.files | Where-Object {
        $F = Join-Path $Dir $_.name
        -not (Test-Path -LiteralPath $F) -or (Get-FileHash -LiteralPath $F -Algorithm SHA256).Hash.ToLower() -ne $_.sha256 })
    if (-not $Have) {
        $Temp = Join-Path ([System.IO.Path]::GetTempPath()) $Zip.fileName
        try {
            Save-File $Zip.downloadLink $Temp
            if ((Get-Item -LiteralPath $Temp).Length -ne [long]$Zip.size) { throw "ambientcg:$Id download is not $($Zip.size) bytes" }
            if (Test-Path -LiteralPath $Dir) { Remove-Item -LiteralPath $Dir -Recurse -Force }
            New-Item -ItemType Directory -Force $Dir | Out-Null
            $Archive = [System.IO.Compression.ZipFile]::OpenRead($Temp)
            try {
                foreach ($Entry in $Archive.Entries) {
                    if ($Entry.Name -match $AcgKeep) {
                        [System.IO.Compression.ZipFileExtensions]::ExtractToFile($Entry, (Join-Path $Dir $Entry.Name), $true)
                    }
                }
            } finally { $Archive.Dispose() }
        } finally { if (Test-Path -LiteralPath $Temp) { Remove-Item -LiteralPath $Temp -Force } }
    }
    $Records = @(Get-ChildItem -LiteralPath $Dir -File | Sort-Object Name | ForEach-Object { Get-FileRecord $_.FullName $Dir $null })
    if ($Records.Count -eq 0) { throw "ambientcg:$Id gave no maps" }
    $Fetched = if ($Known) { $Known.fetched } else { $Today }
    $Manifest["ambientcg:$Id"] = [pscustomobject][ordered]@{ provider = 'ambientcg'; id = $Id; licence = 'CC0-1.0'
        page = "https://ambientcg.com/a/$Id"; api = "https://ambientcg.com/api/v2/full_json?id=$Id&include=downloadData"; resolution = $Resolution; fetched = $Fetched; files = $Records }
    $Done++
}
if ($Missing.Count -gt 0) { throw "These ids do not exist at their source: $($Missing -join ', ')" }
if ($Validate) {
    Write-Host "All $($Want.polyhaven.Count) Poly Haven and $($Want.ambientcg.Count) ambientCG ids exist."
    return
}
$Sorted = @($Manifest.Keys | Sort-Object | ForEach-Object { $Manifest[$_] })
$Out = [ordered]@{
    about = 'Written by scripts/fetch-cc0.ps1: the CC0 texture sets fetched into data/art/cc0 (git-ignored). Every set is CC0 1.0 (https://creativecommons.org/publicdomain/zero/1.0/); Poly Haven and ambientCG ask for no credit, Credits.txt gives one anyway.'
    user_agent = $UserAgent
    assets = $Sorted
}
New-Item -ItemType Directory -Force (Split-Path -Parent $ManifestPath) | Out-Null
[System.IO.File]::WriteAllText($ManifestPath, (($Out | ConvertTo-Json -Depth 6) + "`n"), (New-Object System.Text.UTF8Encoding($false)))
Write-Host "Fetched or checked $Done sets into $OutRoot; manifest: $ManifestPath"
