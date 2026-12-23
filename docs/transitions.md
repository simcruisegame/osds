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

## Paved joins: one rule where two paved pieces meet

A Transition is paved to ground. Where two **paved** pieces meet (a race track and its apron, pit road's entry and exit, a track and an infield or access road, a street junction, a merge, a ramp) there is one rule, in `paved_joins` of `data/knowledge/transitions.json` (numbers there, with sources; the road and track code reads them from it, `OsdsTransitions::PavedJoins`):

1. **One surface.** Along the join both pieces take the same height: the shared one where there is one (a banked oval's one racing surface, `OsdsTracks::SurfaceAt`, which every racing, apron and pit ribbon takes), otherwise the junction's join heights (`JoinHeight` in `OsdsRoadNetwork.cpp`, which matches the other piece's triangles, not its profile).
2. **No blend slab.** A piece never lies coplanar on top of another: the one that yields (a pit lane running onto the racing surface) lies `yield_under_m` under it, so the other's surface is the one seen and driven, with no flicker and no jagged quads showing through.
3. **No step, no fold.** Across the join no step over `max_step_m` on a racing surface or carriageway (`max_apron_step_m` on an apron or pit lane), no change of cross slope over `max_rollover_pct` between adjacent lanes, no crease over `max_crease_deg`. A banked oval rounds off below its bottom edge over `apron_round_m` and holds level for `apron_hold_m`; a track ribbon's low-side shoulder runs on down at its crossfall.
4. **Ground fills gaps at the surface's height.** Between two paved pieces the ground is the shared surface (`OsdsTracks::ApronAt` inside an oval), never a dip. Outside an oval's top edge it holds that edge's height for 7 m (estimate: wall and walkway, up to the stands), then eases to the ground there over 28 m (estimate; `OsdsTracks::ShelfAt`). That shelf is part of the source ground (`OsdsTileBuilder::ShelveOval`), laid before a road, a building or a stand is built, so all of them stand on it. It comes from the bundled heights alone, so a Tile's edge gets it in both Tiles and there is no notch at a Seam. Source ground that stands over the track or its apron goes under them there too, fully as far in as a pit road holds the surface (`apron_hold_m` and 7 m, estimate) and easing out by 35 m, and a road on the oval is lifted beside a Seam only where the ground stands over the oval's surface at the Seam itself (`OSDS.World.Tracks.LapAlongSeam`). `osds.World.OvalShelf` 0 turns it off: then the run-off section alone shapes the ground there (as in 4.2), out to about 12 m past the edge, with a notch at each Seam that a swept grandstand crosses at the run-off's height (`OsdsTileBuilder::SeamRunOffAt`). `OSDS.World.Tracks.ShelfBuiltTiles` checks the Tile edges, a road beside the wall and the stands' front. No test compares a building's door with the ground on the shelf.
5. **Collision is the visible surface.** The tile's collision is built from the same triangles.
6. **Inside a race venue the track owns the ground.** A mapped street, service or access way never lies on an oval's racing surface: its span is cut where its edge comes within `venue_clear_m` of the surface, unless it is a bridge over the track or within 30 m (estimate) of one. Beside the oval (apron, infield edge) it lies on the apron's ground, as the pit lane does. Street markings go with it; the track's own lines are the only paint on the racing surface, and the double yellow line at the bottom of the banking is drawn only where the track's data says its line is yellow (`out_of_bounds_line` in `data/tracks/tracks.json`: "yellow" at Daytona Beach, Florida and Lincoln, Alabama; "white" at Hampton, Georgia, which has the same rule with a white line).

7. **The track wins.** On a track tile the racing surface is laid before any street, whatever the street's class. On a banked oval only the lap owns the racing surface: a raceway ribbon mostly off the loop or straying from the mapped line (a pit lane, an unnamed pit connector, a road course) yields (`bYieldsToOval`): it lies `yield_under_m` under the surface, draws no lines on it, and its open ends there get no skirt. A ribbon meeting the oval's surface is built with nine columns across instead of five, the extra ones on the surface, so its chords across the apron rounding stay within a centimetre of it.

Rules 2, 6 and 7 are behind `osds.World.OvalRules`, **off by default** in 4.3 (what happens without it is the 4.2 build). The first version left a 13 cm lip on the bottom edge at Bristol, Tennessee, at eight places round the lap (run of 2026-12-21): a pit connector could be laid before the lap, and then neither joined the other. The order is fixed (the lap is laid before everything that yields to it), but not yet proven in a build. Turn it on by default only when `OSDS.Network.Tracks.AcrossSteps` passes at Bristol, Tennessee with `OSDS_OVAL_RULES=1`.

With the Seam Web's `osds.World.SeamWeb.Tracks` (and `Pave` and `Ground`) these rules act too, with one difference: the piece that yields lies at the oval's own height and is cut at the lap's edge, instead of lying `yield_under_m` under it, and a street runs on until both its edges are 1.2 m (estimate) under that edge before it is cut. See [reference/seam-web.md](reference/seam-web.md).

Checked by `OSDS.Network.Tracks.AcrossSteps` (samples across every oval from 15 m inside to the wall, and across road courses, every 10 m round the lap, so every pit entry and exit; fails on a step, a hole, a crease between paved pieces, a street on the racing surface, or a step along or across a 40 m square round each spot a drive felt a bump, such as 36.514318, -82.256243 at Bristol, Tennessee) and, for streets, by `OSDS.World.EdgeSteps` on the bundled tiles.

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

Where the built edge (a shoulder or a town edge with no kerb) meets the ground, the edge grades onto the terrain over 1.5 m instead of standing on a vertical skirt, except at a bridge, near another carriageway and at a Seam. `OsdsRoadCheck::FindEdgeSteps` samples the surface across every station's outer edge every 5 cm and reports any change over 5 cm; `OSDS.World.EdgeSteps.Synthetic` (country road and race track, flat and on a 7 % side slope) allows none, and `OSDS.World.EdgeSteps.BundledTiles` is a ratchet (2026-12-05: 34909 before town and track edges were graded, 497 after, 74 of them away from other roads). Its log counts every step away from other roads by kind, one `EDGEKIND` line each: what lies on both sides (ground, verge, shoulder, road) and whether a walk, another road's edge or the tile's edge is beside it.

## Noise

The ragged edge is world-anchored deterministic noise, evaluated in the shader from world metres (the same field the asphalt edge uses, #129). It is not seeded per tile, so both Tiles of a Seam draw the same line and a cache rebuild draws the same edge (ADR 0005).

## What the tile build reads today

| Row | Ground shape (foreslope, ditch, backslope, fill, reach) | Blend |
|---|---|---|
| `rural_shoulder_ditch`, `highway_shoulder`, `gravel_road`, `track_runoff` | read, beyond the built edge | read |
| `city_kerb_gutter`, `suburban_edge`, `driveway` | not yet (the kerb, gutter, sidewalk and town-edge geometry is still `OsdsRoadSection`; a test pins the table's widths and drops to those constants) | read |
| `wall_base` | not read by the tile build | not read |

Row choice (`OsdsTransitions::For`) is a function of the road's tags only (edge kind, unpaved, service, class), so both Tiles of a Seam pick the same row. The blend distance is computed from the tile's own roads: a road that only the neighbouring Tile sees is not blended on this Tile's side of the Seam (the ground's conditioning has the same limit).
