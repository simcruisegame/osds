# Game dev playbook (4.0)

Written on 2026-12-05 after a study loop on how shipped open-world and racing games solve our problems. Four experts read our code first, then read the public talks and docs. Nothing here was run in the game. Each number names its source or is marked "(estimate)". Verify a `file:line` before you repeat it.

## Five rules that the studios share

1. **One source of truth for each tile.** One road-distance field and one water map. Height, ground material and plant placement read the same maps (Horizon Zero Dawn, Ghost Recon Wildlands).
2. **A fixed layer order.** Terrain, water, roads, railways, forest, buildings. A later layer cuts the earlier layers. Our priority for a ground cell: road, building, water, sand, plants.
3. **Keep every source tag, then classify.** When the data is doubtful, show the safe look. For water the safe look is dry ground.
4. **A check pass after generation.** Compare the result with terrain and roads. Give each drop or change a reason code. Show it in a debug view.
5. **Tests on each change. Red stops work.** Revert a change that makes a test red; then find the cause.

## Roads and terrain

- The ditch, verge and back slope are ribbon geometry. A 2.2 m terrain cell cannot hold a 0.6 m ditch (`OsdsTileBuilder.cpp:32`, `SideProfile` at `:145`). Source: BeamNG Road Architect docs.
- The blend reach increases with the cut or fill height (`OsdsTileBuilder.cpp:856`). Sources: BeamNG, Unreal Landscape Splines.
- Raise-only and lower-only stamps for all road classes (`OsdsTileBuilder.cpp:933-935`). Source: Unreal Landscape Patch.
- Dither or morph each change of detail level. The 550 m ring is a hard switch (`OsdsRegionalTerrain.cpp:129`). Sources: Call of Duty 2023 (Advances in Real-Time Rendering), Cesium, Serious Sam 4 (GDC 2019).
- Height blend at material edges (`OsdsWorldResources.cpp:496-504`).
- Plants use the same road-distance field as the ground; density increases gradually from the edge (`OsdsTrees.cpp:899-905, 978-991, 1144`).
- Tracks are class "raceway". `OsdsTransitions::For` tests for "track", so tracks get the rural ditch profile.
- Runtime Virtual Texture blending: rejected (memory cost on the owner's PC).

## Water and world rules

- Carry `intermittent`, `brunnel`, `water=ditch`, `water=drain`, `landuse=basin` from the helper (`helper/atlas.mjs:166`; parse at `OsdsTileData.cpp:344-367`; mesh gate at `OsdsTileBuilder.cpp:381`). These are dry by default.
- Water less than 10 m wide or 2,000 m2 (estimate) needs agreement from a second source: NHD or the aerial `water_prob` (`OsdsAerialEye.cpp:120`). X-Plane 10 removes small odd rivers. Microsoft Flight Simulator shows dry washes as rivers 15 to 23 m wide (a known fault).
- Reject level water where the ground height range inside the polygon is more than 2 m (estimate) (`OsdsTileBuilder.cpp:716-732`).
- The ground shader lets water win over paved ground (`OsdsWorldResources.cpp:282`). Road must win.
- NHD codes: 46006 all year, 46003 part of the year, 46007 only after rain, 39004 lake all year, 36100 playa, 48400 wash, 33600 canal or ditch. Source: USGS.
- Test places for the hard cases go in `data/test-places.json`: a Tucson wash, a playa, a detention basin, a lake that has water all year.

## Tracks, kerbs and run-off

- Shipped sims use a laser scan for each track. We use rules and 1 m elevation data. 3DEP QL2 has 2 points/m2 and 10 cm height error (USGS), so it shows hills but not a 50 mm kerb.
- P0: a kerb is a sloped collision strip, 1 to 2 m wide and 25 to 50 mm high, with its own surface kind. Kerbs are paint today (`OsdsTrackDetail.cpp:13, 23, 437-457`). Assetto Corsa kerb grip: 0.92.
- P0: run-off slows the car. Grass grip is 0.8 today (`OsdsWorldTile.cpp:180`). Use grass about 0.5 (estimate) and a gravel bed with drag. FIM gravel bed: 25 cm deep, grain 8 to 20 mm.
- P0: bake the centre height and crossfall from 1 m data for all 36 tracks. Pass: 0.15 m RMS or less. The road smoothing is 40 m today (`OsdsRoadNetwork.cpp:22, 1008`).
- P1: track limits from `SurfaceAtFace` (`OsdsWorldTile.cpp:134`). Four wheels off = lap not valid. Two wheels on a kerb is OK.
- P1: walls and run-off by rule. FIA Appendix O: width 12 m minimum, grid 15 m, white line 10 cm, verge 1 to 5 m, camber 1.5 to 3 %.
- P1: width from aerial photo edges, not the 13 m guess.
- P2: bumps as height noise for the wheel query only; a dark rubber-line decal.
- Doc conflict: `docs/tracks.md` gives Daytona 12.19 m at line 12 and 18 m at line 41.

## Tests and frame rate

- Car physics must give the same result at each frame rate. Benches tick only at 1/60 s (`VehicleBenchWorld.cpp:122`). Test at 1/15, 1/30, 1/50, 1/144 s and with jitter. Source: Gaffer On Games, "Fix Your Timestep".
- Budget gate: the full tier fails if GPU time increases by 3 ms (`scripts/check.ps1:61` has two tiers and no budget).
- Golden frames in two layers: depth and normal with a tight limit, lit frame with a loose limit. Use `-OsdsNoLive`, `-OsdsUtc`, seeded places, dynamic resolution off, frozen clouds. Calibrate with 10 runs; the limit is 2 times the worst run. One golden set for each GPU and driver.
- Hitch columns in `OsdsPerf.csv` (`OsdsPerfSampler.cpp:82`): worst frame, counts above 33, 50 and 100 ms. Pass: 0 frames above 50 ms in 10 minutes.
- One packaged drive for each release candidate (`preflight.ps1 -GameExe`).
- Input delay: measure at 30 fps and 28 W. Pass: less than 100 ms (estimate).
- The tile install budget of 6 ms (`OsdsWorldStreamer.cpp:741`) is 36 % of a 16.7 ms frame.
- `scripts/check.ps1:25-26` runs the view check off screen. `CLAUDE.md` says game tests are never off screen. The tools engineer must settle this.

## First frame budget (all estimates; measure on the owner's PC at 28 W)

| Part | 33.3 ms frame | 16.7 ms frame |
|---|---|---|
| Lumen | 5.5 | 2.5 |
| Shadows | 5.5 | 2.5 |
| Base pass and Nanite | 4.0 | 2.5 |
| Sky, clouds, fog | 3.5 | 1.5 |
| Post and upscaler | 5.0 | 3.0 |
| Mirror | 1.5 | 0.5 |
| Other | 1.5 | 1.0 |
| Spare | 3.5 | 1.5 |
| GPU total | 30 | 15 |

Game thread: 12 ms (6 for tile install) and 8 ms (3). Render thread: 10 ms and 6 ms. The 16.7 ms column is not possible at 28 W with the present presets.

## Sources

Unreal Engine docs (Landscape Splines, Landscape Patch, Water, PCG, Gauntlet, automation tests); BeamNG docs (Road Architect, ground model); Microsoft Flight Simulator SDK (water polygons); Guerrilla Games, GDC 2017 (Horizon Zero Dawn placement); Ubisoft on Ghost Recon Wildlands (80.lv); Avalanche, SIGGRAPH 2015 (Just Cause 3 terrain); Croteam, GDC 2019 (Serious Sam 4); Activision, Advances in Real-Time Rendering 2023; Cesium blog; CARLA docs; FIA Appendix O; FIM circuit standards; public statements from iRacing, Kunos, Studio 397 and Polyphony on laser scans; Rare talks on automated tests; Gaffer On Games; USGS (NHD, 3DEP). Read for reference only. Do not copy code.
