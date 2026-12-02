# How buildings are shaded (the Material layer, #178 part 1)

## Why every wall looked alike (before)

Read from `OsdsWorldResources.cpp` (the building shader) on main at `6789b721`:

1. **One look, set by hand.** Every wall kind (render, brick, siding, block, stone, cast concrete, metal) went through the same branch. A wall's roughness was 0.88 unless it was block or concrete (0.95) or ribbed metal (0.5): three numbers for seven materials, none from the Material knowledge. Roofs were 0.93, trim 0.86, whatever they were made of.
2. **No specular at all.** The material's Specular pin was never connected, so every surface, glass and vinyl and brick included, got the engine default F0 0.04. A window pane reflected 4 % (one surface); the knowledge's exterior reflectance for a double-glazed pane is 0.08 (Vitro, `surface:glass_curtain`).
3. **No metal.** Metallic was 0 on every wall. Ribbed metal panels and galvanized sheet were painted dielectrics, so they had no tight highlight.
4. **No relief.** Joints, laps and ribs were drawn as darker or lighter colour only. The normal carried a 0.8-2.6 % undulation and nothing else, so a raking sun showed nothing: no mortar depth, no lap shadow, no rib.
5. **The knowledge was not read.** `data/knowledge/materials.json` was a table nobody loaded (its doc said so). Wall colours came from hand-picked paint palettes capped at albedo 0.70; brick, concrete and metal colours were not measured values.
6. **Brick texture needs CARLA.** The photographed brick came from `Content/Carla`, which a checkout without the fetch does not have: those walls fell back to drawn coursing with flat colour.
7. **No wet response.** Only the road took the weather feed's `Wet`; walls and roofs never darkened or glossed in rain.
8. **Roofs were one surface.** Shingle, tile, membrane and metal differed by vertex colour only.

## What the Material layer does

- **Resolve.** Every wall, roof and (for the glass) window resolves to a Material knowledge id (`OsdsMaterialLayer::WallRow`, `RoofRow`): the mapped `building:material` or `roof:material` first, else the coarse kind the place's construction statistics gave (US Census Survey of Construction by region) with this place's finish (sand-finish stucco in the desert and tropics, vinyl or painted wood siding, painted metal or galvanized or rusted sheet).
- **Index, not permutation.** One building material for all of them. The row travels in the integer of UV1.y above the old coarse kind (`code = coarse + 8 x row`), so no mesh layer, no shader permutation. The shader reads a 3-texel-per-row table built from `materials.json` at start (F0, roughness, metal, wet albedo and roughness, age, dust) and a row of tuning for the scan (below).
- **Light answers the material.** Roughness and F0 from the table (brick 1.0, stucco 0.9, painted metal 0.4, vinyl 0.5, glass 0.02); galvanized steel is metal with its measured F0 colour; panes reflect 8 %. Unpainted materials (brick, stone, cast concrete, bare steel) take the knowledge's measured colour with a lot-to-lot spread per building; painted ones keep the paint palette.
- **Relief.** Joints, laps, ribs and panel reveals have a real profile (brick joints recessed 8 mm with a 4 mm eased edge, block likewise, ashlar 10 mm, panel reveals 12 mm, lap boards leaning out 5 degrees) cut from the same module as the drawn joints, and a raking sun shows it. Each scan's normal map adds the finish's grain (plaster, concrete, plank, sheet, tile).
- **Scans.** Eight CC0 Poly Haven sets in a 4 x 2 atlas (`grey_plaster`, `painted_concrete`, `concrete`, `weathered_plank_siding`, `box_profile_metal_sheet`, `corrugated_iron`, `rusty_metal`, `grey_roof_tiles`), fetched by `scripts/fetch-cc0.ps1` (#181) into `data/art/cc0`. Albedo is a ratio over the scan's mean, so the wall keeps its own colour; roughness likewise. Two samples, one turned 37 degrees, blend by a slow noise so a tile never shows; a seed offsets each building. Low spots in the scan (height) collect dirt. Without the fetch the layer still gives roughness, F0, metal, wet and the relief of the drawn joints.
- **Macro variation.** Per-building seed offset into the scan, per-building lot of colour for unpainted materials, per-building age (the table's aged scale and dust), the wall's existing stains and splash.
- **Wet.** `Wet` (the weather feed's road water) now reaches the building material: albedo times the row's wet scale, roughness to the row's wet roughness. Dry by default.
- **A/B.** `-OsdsNoMaterialLayer` switches the layer off in the same build (the "before" frames).

## Tuning numbers that are not in the knowledge (all estimates)

Per-row scan tile size (0.8-2.0 m), normal strength, roughness variation and cavity depth are in `OsdsMaterialLayer.cpp` (`Entries`); the joint depths above; the age and dust blend strengths (0.3 of the table's dust on a roof, a quarter on a wall); the scan fade (full detail until a pixel spans 8 texels). Tune them against photographs; they are not measurements.
