# The asset knowledge map

`data/knowledge/assets/carla.json` says, for every one of the 4,404 assets in `Content/Carla` (CARLA simulator
content, CC BY 4.0), what it is, whether OSDS may use it, and how a builder places it. It is made by
`scripts/carla-asset-map.py` from:

- `data/carla/inventory.json`: every asset's path, type and size on disk (`scripts/carla-inventory.py`);
- the off-screen render pass (`scripts/carla-prop-sheets.ps1`): each mesh's size, triangles, levels of detail,
  materials, textures and collision, and a contact sheet per folder to look at
  (`D:\osds-youtube\work\4.3\carla\sheet-*.jpg`, not in git);
- `data/carla/props.json`: what the game placed before the map (`scripts/carla-catalog.py`);
- `data/carla/licence-review.json`: licence-scan hits looked at by hand (`scripts/carla-licence-scan.py`).

Run, after a new render pass or a rule change:

```
python scripts/carla-inventory.py --meta D:/osds-youtube/work/4.3/carla/raw/meta.json
python scripts/carla-asset-map.py
```

## Switches

The asset map and its dressing default to 1. `osds.World.AssetMap` loads the catalogue at startup.
`osds.World.AssetDressing` applies to new Tiles. To compare against the older catalogue and placement,
launch with `-DPCVars=osds.World.AssetMap=0,osds.World.AssetDressing=0`.
`osds.World.WorldProps` (default 1, new Tiles) places the 29 rows of `data/knowledge/assets/world-props.json`: benches and sunk
boulders by this map, cows in pastures (`OsdsWorldProps`: a mapped meadow, or farmland and grassland with a mapped fence, never a park, golf course or orchard, outside towns, at most two
herds and 14 cows a Tile), dogs in fenced yards, fire pits and garden things by World Sense and `yard-objects.json`, tools and work
lights behind the team trucks and on garage walls. Each model is read on a worker the first time a Tile needs it (`late`), has
coarser meshes (`lods`) and its own collision boxes (`boxes_cm`). 0 leaves them out.

`osds.World.AssetDressing.More` (default 1, new Tiles) places the rows of `data/knowledge/assets/more.json`, kept by hand beside
`carla.json`: planters, cafe tables, scaffolds, bollard rows, concrete blocks, trash cans, park tables, and walls where the map has them.
It also puts barriers, tyres and tables behind the team trucks and gives the two placed CARLA models without simple collision
(`SM_Dumpster`, and `SM_DebrisContainer` of the work zones, which are off by default) a box. 0: as in 4.3.
`python scripts/check-assets.py --size` proves every model is a file and says what the rows add.

Fences follow explicitly mapped fence lines. They need room clear of roads, sidewalks and buildings and are skipped on
downtown or main-street blocks. A Tile can place up to 300 segments. Track cards handle barriers and fences at race
venues. Sidewalk furniture keeps 6 m from other carriageways. Bins, benches, planters and bollards on a sidewalk throw
a shadow within 25 m of the camera (`osds.World.AssetDressing.Shadows`, 0: none). Other small props and fences cast no
shadow, and fences cull at 250 m. Inferred work zones use `osds.World.AssetDressing.WorkZones`, which defaults to 0.

Street trees by rule (`osds.World.StreetTrees`, default 0 until their frame time is measured) fill what the canopy map misses: rows behind the kerb of sidewalks
2.5 m or wider, about 9 m apart, 6 m or more from a measured crown, at most 120 a Tile and none past 160 trees with the measured ones (all estimates). They carry no
species or survey: a real block may have none.

## Format

Top level: `version`, `about`, `licence`, `sources` (the references the rules name), `places`, `bands`, `kinds`,
`species`, `marks`, `surfaces`, `summary`, `entries`, `assets`.

**`assets`**: one row per asset.

| field | meaning |
|---|---|
| `path`, `type`, `bytes` | the asset, its type (static_mesh, material_instance, texture, decal, ...), its size on disk |
| `size_m`, `tris`, `lods`, `materials`, `max_texture` | measured by the render pass (meshes) |
| `role` | `place` (a builder stands it in the world), `furniture` (street or yard object, street-prop material), `kit` (a part for a builder OSDS does not have yet), `adapt` (usable after a change: a US sign face, a retint, a species check), `material` (a surface of the Material knowledge), `mark` (a decal: a Brush of God mark), `dependency` (a material or texture other assets need), `unusable` |
| `status` | `placed` (in the world), `dependency` (cooked because a placed model needs it), `mapped` (known, with rules; no builder yet), `unusable` |
| `tier` | `light` (every install), `full` (the Full install only), `none` (never cooked) |
| `kind`, `why` | the kind it is placed as; why it has this role (for `unusable`, the exact reason) |
| `size_check` | its height against the real thing's (`kinds.*.real_h_m`), and the scale applied |
| `mark`, `cause` | for decals and fallen leaves: the Brush of God mark (`data/knowledge/brush.json`) and what makes it |
| `surface` | for materials: the Material knowledge surface (`data/knowledge/materials.json`); by name, an estimate |
| `species`, `bands`, `range` | for plants: the species, the climate bands, the US range (USDA zones) |

**`kinds`**: the builder's knowledge of each kind: `thing` (the real-world object), `tier`, `cull_m`, `shadow`,
`collide`, `real_h_m` (the real height range), `place` (the placement rules below), `osm` (the OpenStreetMap tags
where it belongs), `pairs` (what stands with it), `sources` (keys of `sources`), `note`.

**`entries`**: the rows the game reads (`OsdsCarlaCatalog`, after `data/carla/props.json`): the props.json
format (`key`, `path`, `kind`, `bands`, `cull_m`, `shadow`, `shadow_m`, `collide`, `min_scale`, `max_scale`,
`size_m`, `scale_xyz`, `yaw_deg`, `furniture`, `tint`, ...) plus `tier` and a `place` block:

| `place` field | meaning |
|---|---|
| `where` | `sidewalk` (furniture zone by the kerb, keeps the 1.2 m access route), `frontage` (against the buildings), `verge` (just off a rural edge), `roadside` (further out), `paddock` (race venue: pit and track sides), `gutter` (in the gutter pan), `fence_line` (a fence along the road), `work_zone` (road work, MUTCD rules in code), `back_lot` (behind shops: `PlaceKind`), `behind_walk` (on the open ground behind a sidewalk, never on paving, a car park or a driveway; the `verge` rows of `more.json` keep the same rule), `wall_line` (along a wall OSM maps) |
| `row_gap_m` | a group is one row of the same model with this much air between two pieces |
| `near_trade_m` | only within this distance of a mapped shop, restaurant or hotel |
| `places` | the place types it belongs to: `downtown`, `main_street`, `strip`, `suburb`, `park`, `rural`, `highway`, `race_venue` (empty: all) |
| `per_100m` | groups per 100 m of road side (for `fence_line`: the share of road sides fenced; 0 = only where OSM maps a fence) |
| `spacing_m` | least distance between groups of the kind on one road side |
| `setback_m`, `setback_span_m` | distance beyond the kerb or paved edge, and the random extra |
| `depth_m` | how deep the thing is across the walk (default twice `radius_m`) |
| `cluster_min`, `cluster_max`, `cluster_r_m` | pieces in a group and the group's radius (spread along the road) |
| `facing`, `yaw_jitter_deg` | `road`, `away`, `along` or `random`; random turn on top |
| `seasons` | only in these seasons (empty: all) |
| `facts` | place facts that multiply the density (`region:northeast: 2.0`) |
| `radius_m`, `length_m`, `z_offset_m` | footprint for the overlap check; a fence piece's length; a raise or sink (a grate sits flush) |

A row's `textures` (colour, normal, ORM; paths) say that the model's CARLA material cannot draw as instances (no usage
flag, or it does not compile): it takes the game's own prop material with these maps (`OWN_MATERIAL` in the script,
`OsdsStreetProps::OwnMaterial`). The test `OSDS.World.CarlaAssets.NoGrey` finds such models. Under `check.ps1` (no renderer)
it finds a missing flag, or a material function or parameter collection that the material uses and was not fetched; other compile errors only show in an editor with a renderer.

The model's pivot does not matter: a map entry stands on its bounding box's bottom centre (`OsdsWorldTile`).

## How the builders use it (API)

C++ (`World/OsdsCarlaCatalog.h`):

- `OsdsCarlaCatalog::Find(Kind, Band)`: every entry of a kind for a climate band (`BandAt(lat, lon)`);
- `OsdsCarlaCatalog::FindWhere(Where, Place, Band)`: the entries that go in one spot of one place type;
- `OsdsCarlaCatalog::Entries()[i]`: the row (`FOsdsCarlaEntry`: `Where`, `Places`, `Per100m`, `SpacingM`, ...);
- The walk's width for `sidewalk` and `frontage` is the open ground from the kerb to the wall, not the drawn walk
  (`osds.World.AssetDressing.Streets`, 0: the old rule). Racks, post boxes and cabinets stand by rule where the map tile
  has none of the kind. A `frontage` piece needs a wall within 11 m of the kerb and stands against it. Each tile logs its counts by kind, the open widths and why spots were given up;
- `OsdsAssetDressing::PlaceType(Ribbon, Cell, Side, bKerb, WalkM = 0, bDenseCore = false)`: the place type of a road side (a curbed side with a sidewalk of 3 m or more, or in a dense-core district, counts as downtown or main street);
- a road side without a kerb is `rural` only outside towns: the helper's `around` counts (`helper/around.mjs`: buildings,
  paths and streets round the tile) decide, `osds.World.UrbanArea` 0 turns that off. A park's road in a town has no utility poles. In a town no row that also stands at
  `rural` places goes on a verge, highways included;
- `OsdsAssetDressing::PlaceKind(Context, Kind, P, Front, Z, Hash)`: stand one model of a kind at a spot (used by
  `OsdsScenery` behind shops);
- a builder adds an `FOsdsPropInstance` (`Entry`, `LocationCm`, `YawDeg`, `Scale`) to `B.PropInstances`;
  `OsdsWorldTile` draws one instanced component per model with the entry's cull distance, shadow and collision.

`OsdsAssetDressing::Build` runs after the street furniture in each tile build and places: road work on major
roads, the `sidewalk`, `frontage`, `verge`, `roadside`, `paddock` and `gutter` kinds of each road side, and fence
lines. Console: `osds.World.AssetDressing 0` turns it off (tiles built after), `osds.World.AssetDressingScale`
(0.25-2) scales its density.

**Race venues** (the track-stand builder, `D:\osds-stands`): read the JSON, take `kinds` whose `place.places`
holds `race_venue` (`jersey_barrier`, `crowd_barrier`, `water_barrier`, `crash_cushion`, `paddock_toilet`,
`flagpole`) and the `entries` of those kinds; in C++ call `FindWhere(TEXT("paddock"), TEXT("race_venue"), Band)`.
The dressing already stands them along pit and track ribbons (`bPit`, `bTrack`), never on the carriageway; a
stand builder that wants its own layout reads the same rows and adds `FOsdsPropInstance`s.

The map answers "what fits here" by: climate band (`bands`, from latitude and longitude), place type (`places`),
OSM tags (`osm` of the kind), season (`seasons`), and place facts (`facts`: region, climate, district).

## Tiers and chunks (Light and Full installs)

One build makes both installs.

- **Light** (chunk 0): everything the game placed before the map, and the map's `light` kinds (cones, drums,
  ROAD WORK stands, dumpsters, trash bags, pallets, kerb bags, storm-drain grates, rail fences). The
  `OsdsBuildWorldMaterials` commandlet writes `/Game/World/Materials/DA_OsdsCarlaCookList`: hard references to
  these (an always-cooked folder), so they and their materials and textures cook into chunk 0.
- **Full** (chunk 1): the map's `full` kinds as well. The same commandlet writes
  `/Game/World/Materials/PAL_OsdsCarlaFull`, a Primary Asset Label (chunk 1, always cook) listing them.
  `bGenerateChunks=True` (`Config/DefaultGame.ini`) makes the cook write them to `pakchunk1-Windows.*`; what both
  chunks need stays in chunk 0.
- `scripts/package.ps1 -Zip` writes the Full zip and `...-light.zip` without `pakchunk1-*`;
  `scripts/installer.ps1 -Light` builds both installers (`osds.iss`: `Edition`, `ExtraExcludes`).
- The game needs no switch: `OsdsCarlaCatalog` keeps only entries whose package exists, so in the Light install
  the Full-tier kinds are simply empty and the builders place what is there.
- Nothing else of `Content/Carla` is cooked: no rule cooks the folder; `unusable` and `mapped` assets never reach
  a package unless a placed model references them.

Tier rule: `light` for kinds a drive meets every few minutes anywhere in the US (road work, back lots, the kerb);
`full` for the rest (fences, paddock, yard, billboards, boulders, hay, litter, planters).

## Legal

All of `Content/Carla` is CC BY 4.0 (`Content/Carla/LICENSE.txt`); attribution: `licenses/CARLA.txt`,
`CREDITS.md` ("CARLA art"), the packaged `CREDITS.txt` (`scripts/package.ps1`). Not CARLA's own: content with
third-party textures (Textures.com, Megascans) or logos is never fetched (`data/carla/skip.json`, applied by
`scripts/fetch-carla.ps1`). `scripts/carla-licence-scan.py` scans every package for further markers (texture
sites, Megascans, SpeedTree, fonts, brand words) into `data/carla/licence-scan.json`; each hit is looked at and
recorded in `data/carla/licence-review.json` (`clear` or `exclude` with the reason); `exclude` makes the asset
`unusable`. Billboards stay blank; no sign carries a brand.

Result of the 2026-12-21 review: 575 packages had a marker. 564 were 3-4 byte matches inside compressed texture
or mesh data with no readable name, path or text. The 11 readable ones are all clear: 8 pothole textures whose
source path names a `NO_MEGASCANS` folder, one CARLA function whose node comment says "megascans", and two
foliage masters that call the engine's own `SpeedTreeColorVariation` function. No fonts, no SpeedTree trees, no
Megascans content. The 16 assets with the UAB university logo are unusable (no logos).

## How much of CARLA is used

`summary` in `carla.json` counts every one of the 4,404 packages once (`python scripts/carla-asset-map.py`):

| Status | Count | What it means |
|---|---|---|
| used directly | 526 | placed by a builder as CARLA made it (props, plants, fences, signs, barriers) |
| used after adapting | 13 | placed after a change: scaled to a real size, re-banded, or as yard furniture |
| mapped | 2,451 | materials, textures, decals and kit parts the placed meshes need, or that feed `materials.json`, the Brush of God marks and the kit library |
| unusable | 1,414 | each with its reason in `unusable_reasons` |

The biggest unusable groups: 610 flat roof-cap polygons with no material, 474 pieces cut to one CARLA town,
127 fracture assets (not static meshes), 83 CARLA actor blueprints, 29 meshes whose material parent does not
load here, 17 tree-impostor functions, 16 with a logo, 15 cigarette-butt meshes (4096 px for a 2 cm thing),
12 vehicle and water masters (OSDS draws its own), 7 card plants that draw as dark sheets.
