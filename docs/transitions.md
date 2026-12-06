# Transitions

ADR 0008: where two materials meet there is a Transition with a width, a shape and spill, chosen by setting. This file is the table's format and how the game uses it. The table is `data/knowledge/transitions.json`; the validator is `lab/surface-graph/check-transitions.py` (run by `scripts/check.ps1`).

## One rule, two outputs

A Transition row gives both the **ground's shape** (`ground`) and the **material blend** (`blend`), so the two always agree: the ditch the ground digs is the same place the shader paints grass in.

The tile build (`OsdsTileBuilder`) computes one **signed distance** per ground vertex: metres from the road's outer edge (negative under the road, positive beyond it), and the setting of the nearest road side. The same distance drives:

| Output | Where |
|---|---|
| Ground height (hinge, foreslope, ditch, backslope or fill slope) | terrain pass, `Consider` in `OsdsTileBuilder.cpp`, from the row's `ground` |
| Material blend (width, ragged edge, spill of gravel, dirt, grass) | terrain vertex data read by the ground shader: UV0 = (metres beyond the road's built edge, blend width), UV1 = (raggedness, fade), UV2 = (spill reach, 1 where a Transition reaches the vertex), vertex colour RGB = the spill's gravel, soil and turf shares (a vertex no road reaches has UV2.y = 0) |
| Later: grip ramp and sound fade (Material knowledge `grip`, `sound`) | not yet |

## Settings

| Id | Used for | Code |
|---|---|---|
| `city_kerb_gutter` | town street with a kerb | `EOsdsRoadEdge::Kerb` |
| `suburban_edge` | street edge with no kerb | `EOsdsRoadEdge::Town` |
| `rural_shoulder_ditch` | paved rural road | `EOsdsRoadEdge::Rural` |
| `highway_shoulder` | motorway, trunk | `Rural` on `motorway*`, `trunk*` |
| `gravel_road` | unpaved ribbon | `FOsdsRibbon::bUnpaved` |
| `driveway` | service road, driveway, kerb cut | `FOsdsRibbon::bService` |
| `wall_base` | wall meets ground | not read by the tile build yet |
| `track_runoff` | race track (class `raceway`): level run-off, no ditch | `FOsdsRibbon::bTrack` |

Which row a road side uses is a function of the road's tags only, so both Tiles of a Seam pick the same row.

## Row format

Every number is `{ "value", "source" }`. A source is a tag from the table's `sources` in square brackets, or `(estimate)`. Zero is allowed only where a feature is absent on purpose (a closed section has no ditch).

- `ground`: `edge_width_m` (pavement edge to hinge), `edge_drop_m`, `kerb_reveal_m`, `foreslope_run` (horizontal metres per metre down), `ditch_depth_m`, `ditch_bottom_m`, `backslope_run`, `fill_slope_run`, `reach_m` (how far out the rule shapes the ground before it returns to the natural ground).
- `blend`: `width_m` (the band where the road material wears into the ground material), `raggedness_m` (amplitude of the noise that breaks it), `fade_m`, and `spill`: a list of `{ material, weight, reach_m }` with weights summing to 1.
- `road_material`, `ground_materials`: ids in `data/knowledge/materials.json`.

## The realism lint

Two checks, same rule (ADR 0008: no zero-width Transition):

1. `check-transitions.py`: every row has positive `edge_width_m`, `blend.width_m`, `raggedness_m`, `fade_m` and spill `reach_m`; all material ids exist; every number has a source; weights sum to 1.
2. Automation test `OSDS.World.Transitions`: tiles built at a city street, a rural road, a gravel road and a highway report the Transitions they used (`FOsdsTileBuild::TransitionsUsed`); a tile that used a row with zero width, or whose ground vertices beside a road carry zero blend width, fails.

## Edge steps

Where the built edge (a shoulder or a town edge with no kerb) meets the ground, the edge grades onto the terrain over 1.5 m instead of standing on a vertical skirt, except at a bridge, near another carriageway and at a Seam. `OsdsRoadCheck::FindEdgeSteps` samples the surface across every station's outer edge every 5 cm and reports any change over 5 cm; `OSDS.World.EdgeSteps.Synthetic` (country road and race track, flat and on a 7 % side slope) allows none, and `OSDS.World.EdgeSteps.BundledTiles` is a ratchet (2026-12-05: 34909 before town and track edges were graded, 497 after, 74 of them away from other roads).

## Noise

The ragged edge is world-anchored deterministic noise, evaluated in the shader from world metres (the same field the asphalt edge uses, #129). It is not seeded per tile, so both Tiles of a Seam draw the same line and a cache rebuild draws the same edge (ADR 0005).

## What the tile build reads today

| Row | Ground shape (foreslope, ditch, backslope, fill, reach) | Blend |
|---|---|---|
| `rural_shoulder_ditch`, `highway_shoulder`, `gravel_road`, `track_runoff` | read, beyond the built edge | read |
| `city_kerb_gutter`, `suburban_edge`, `driveway` | not yet (the kerb, gutter, sidewalk and town-edge geometry is still `OsdsRoadSection`; a test pins the table's widths and drops to those constants) | read |
| `wall_base` | not read by the tile build | not read |

Row choice (`OsdsTransitions::For`) is a function of the road's tags only (edge kind, unpaved, service, class), so both Tiles of a Seam pick the same row. The blend distance is computed from the tile's own roads: a road that only the neighbouring Tile sees is not blended on this Tile's side of the Seam (the ground's conditioning has the same limit).
