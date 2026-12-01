<#
.SYNOPSIS
  Puts the parts of NVIDIA's DLSS SDK that OSDS builds with into ThirdParty\DLSS (not in git).

.DESCRIPTION
  The headers, nvsdk_ngx_d.lib and nvngx_dlss.dll come from NVIDIA's Streamline SDK release
  (it carries the NGX SDK in external\ngx-sdk). Their licence is NVIDIA's RTX SDKs licence
  (licenses\NVIDIA DLSS.txt): read it before you fetch. Without these files OSDS still builds and
  runs; every graphics preset then upscales with TSR.

  The source, in this order: -SdkRoot (an unzipped SDK), $env:OSDS_STREAMLINE_SDK,
  C:\osds-thirdparty\Streamline\v2.14.16, else the release zip is downloaded from GitHub and its
  SHA-256 checked. nvngx_dlss.dll must carry a valid NVIDIA signature.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\fetch-dlss.ps1
#>
param([string]$SdkRoot = $env:OSDS_STREAMLINE_SDK)

$ErrorActionPreference = 'Stop'
$Version = 'v2.14.16'
$Url = "https://github.com/NVIDIA-RTX/Streamline/releases/download/$Version/streamline-sdk-$Version.zip"
$Sha256 = '32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b'
$Root = Split-Path -Parent $PSScriptRoot
$Out = Join-Path $Root 'ThirdParty\DLSS'

if (-not $SdkRoot -and (Test-Path "C:\osds-thirdparty\Streamline\$Version")) { $SdkRoot = "C:\osds-thirdparty\Streamline\$Version" }
$Temp = $null
try {
    if (-not $SdkRoot) {
        $Temp = Join-Path ([System.IO.Path]::GetTempPath()) ("osds-dlss-" + [guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory $Temp | Out-Null
        $Zip = Join-Path $Temp 'sdk.zip'
        Write-Host "Downloading $Url (about 260 MB)"
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest -Uri $Url -OutFile $Zip -UseBasicParsing
        $Got = (Get-FileHash $Zip -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($Got -ne $Sha256) { throw "The download's SHA-256 is $Got, not $Sha256. Nothing was installed." }
        $SdkRoot = Join-Path $Temp 'sdk'
        Expand-Archive -Path $Zip -DestinationPath $SdkRoot
    }
    $Ngx = Join-Path $SdkRoot 'external\ngx-sdk'
    $Bin = Join-Path $SdkRoot 'bin\x64'
    $Files = @(
        @{ From = Join-Path $Bin 'nvngx_dlss.dll'; To = 'bin' },
        @{ From = Join-Path $Bin 'nvngx_dlss.license.txt'; To = 'bin' },
        @{ From = Join-Path $Ngx 'lib\Windows_x86_64\nvsdk_ngx_d.lib'; To = 'lib' },
        @{ From = Join-Path $Ngx 'license.txt'; To = '.' }
    )
    $Headers = Get-ChildItem (Join-Path $Ngx 'include') -Filter 'nvsdk_ngx*.h' -ErrorAction SilentlyContinue
    foreach ($H in $Headers) { $Files += @{ From = $H.FullName; To = 'include' } }
    $Missing = @($Files | Where-Object { -not (Test-Path $_.From) } | ForEach-Object { $_.From })
    if ($Missing.Count -or -not $Headers) { throw "Not a Streamline $Version SDK at '$SdkRoot'; missing: $($Missing -join ', ')" }
    $Signature = Get-AuthenticodeSignature (Join-Path $Bin 'nvngx_dlss.dll')
    if ($Signature.Status -ne 'Valid' -or $Signature.SignerCertificate.Subject -notmatch 'NVIDIA') {
        throw "nvngx_dlss.dll has no valid NVIDIA signature ($($Signature.Status)). Nothing was installed."
    }
    foreach ($F in $Files) {
        $Dir = Join-Path $Out $F.To
        New-Item -ItemType Directory -Force $Dir | Out-Null
        Copy-Item $F.From $Dir -Force
    }
    Write-Host "DLSS SDK ($Version) is in $Out. Rebuild: scripts\check.ps1 -Tier fast -ForceBuild"
}
finally {
    if ($Temp -and (Test-Path $Temp)) { Remove-Item -Recurse -Force $Temp }
}
