<#
  The CC0 photo scans the game opens from data\art\cc0 (not in git: scripts\fetch-cc0.ps1). Dot-source this file.
  The lawn's blades and the twelve wall and roof sets (OsdsMaterialLayer.cpp, AtlasSets; the helper tests compare
  the two lists). The ground's own scans are already baked into data\art\detail-kit.
  scripts\package.ps1 stops before the cook when one is missing, and scripts\preflight.ps1 before the first drive.
#>
$script:ShippedScanSets = @('grey_plaster', 'painted_concrete', 'concrete', 'weathered_plank_siding', 'box_profile_metal_sheet', 'corrugated_iron',
    'rusty_metal', 'grey_roof_tiles', 'clay_roof_tiles_02', 'exterior_wall_cladding_02', 'sandstone_blocks_05', 'white_stucco_02')
$script:ShippedScans = @('ambientcg\Grass004\Grass004_2K-JPG_Color.jpg') + @(foreach ($Set in $script:ShippedScanSets) {
    foreach ($Kind in 'diff', 'nor_gl', 'rough', 'ao', 'disp') { "polyhaven\$Set\${Set}_${Kind}_1k.jpg" }
})

function Get-MissingScans([string]$Root) {
    # The scans that are not under <Root>\data\art\cc0 (Root: the checkout, or a package's OSDS folder), or are empty.
    @($script:ShippedScans | Where-Object {
        $F = Get-Item -LiteralPath (Join-Path $Root "data\art\cc0\$_") -ErrorAction SilentlyContinue
        -not $F -or $F.Length -eq 0
    })
}
