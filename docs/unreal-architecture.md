# Unreal client architecture: how the code is organised

## In short

- This page describes how the Unreal Engine version of OSDS is built inside, one section per area. It is for developers who want to change the code.
- It is a detailed reference. For a guided tour of all the parts, start with [How OSDS works](technical-deep-dive.md).
- **Car physics:** OSDS's own vehicle model in C++, run on Unreal's Chaos physics thread at a fixed 360 Hz. Chaos only provides the rigid body and collisions.
- **World:** the map helper turns public data into tile documents; the game builds roads, terrain, water and buildings from them around the car, and moves the world origin so long drives stay accurate.
- **Car you see:** the downloaded Sketchfab model of each car, fitted to the car's data and cut into moving parts. The physics never reads from it.
- **Light and sky:** built in C++ at run time, with light in real physical units.
- **Live world:** free public feeds (weather, sea, photos) for the place under the car, with no keys.
- **Driving shell:** controls, steering and pedal shaping, cameras, HUD and rumble. It never applies a force to the car.
- Many sections end with "Known gaps" or "Not yet done": that is where open work is listed.
- History: the Godot client was the reference for behaviour and calibration. Since 11 November 2026 it lives only at the git tag `godot-final` (`git show godot-final:game/<file>`); see the [rewrite design](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/archive/superpowers/2026-11-10-osds-unreal-rewrite-design.md) and the [migration plan](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/archive/superpowers/2026-11-10-osds-unreal-migration.md).

**On this page:** [Car physics](#vehicle-physics-core) · [Real-world streaming](#real-world-streaming) · [Place knowledge graph](#place-knowledge-graph) · [Car presentation](#car-presentation-the-car-you-see) · [Light, sky and rendering](#light-sky-and-rendering) · [Live world and AI detail](#live-world-and-ai-detail) · [Driving shell](#driving-shell) · [The drive (integration)](#the-drive-integration)

## Vehicle physics core

Source: `Source/OSDS/{Public,Private}/Vehicle/`, tests in `Source/OSDS/Private/Tests/Vehicle*`.

### The pieces

| Piece | What it is |
|---|---|
| `FOsdsCarDefinition`, `FOsdsCarDefinitionLoader` | The car file (`data/cars/<id>.json`, canonical) in C++, every field unit-labelled and validated, sources kept. An Unreal calibration overlay (`Content/Vehicle/Calibration/<id>.json`) may replace estimated fields; each overlay states its reason in `_note`, and the bench logs what it changed. |
| `FOsdsVehicleSim` (`OsdsVehicleSim.h`) | The vehicle model, independent of any engine object: a faithful port of `godot-final:game/Powertrain.gd` and `godot-final:game/CarSuspension.gd`. Ray contacts, springs with installed preload, dampers (ratio with a knee, or a shaft-speed dyno table), anti-roll bars, bump stops, camber gain and caster, Ackermann steering with toe, relaxed slip angles with load-dependent relaxation length, the saturating slip-angle curve with camber thrust, the slip-ratio tyre curve with combined slip through a friction ellipse and load sensitivity, wheel inertia solved together with the contact force, locked-wheel sliding, engine torque curve with friction, idle governor and fuel cut, clutch (or converter, or dual clutch) with launch control, automatic (with the 0.45 m/s reverse inhibitor) and manual gearboxes with stalling, torque-sensing differentials (front, rear, centre), service and parking brakes, ABS and traction control on the cars that had them, aerodynamic drag and rolling resistance, plus Godot's steering maps (assisted keys, thumbstick shaping, direct). |
| `OsdsDynamics::*` (`OsdsVehicleDynamics.h`) | The per-stage formulas the model is made of (suspension load, bar and spring rates, relaxed slip angle, friction coefficient, lateral force, one longitudinal substep, engine curve, differential split), unit-tested on their own. |
| `OsdsUnits` (`OsdsUnits.h`) | The only place SI meets Unreal: m to cm, N to kg·cm/s², N·m and kg·m² to their cm² forms, degrees, road-test units, and Godot's axes (X right, Y up, −Z forward) to Unreal's (X forward, Y right, Z up). |
| `UOsdsVehicleMovementComponent` | Puts the model on Chaos. Configures the root body from the car (mass, centre of mass, principal inertia in Unreal axes, Godot's damping, inertia conditioning off, never sleeps) and registers a Chaos sim callback that runs the model on the physics thread before every fixed step. Holds the controls, gearbox commands and telemetry behind one lock. |
| `AOsdsVehicle` | The pawn: a simulating box (the car file's collision box, centred `collision_box_y` above the Godot car origin) plus the movement component, with the driving-shell interface. |
| `FOsdsVehicleTelemetry` | What HUD, rumble, audio and presentation read: speed, rpm, gear text, manual/reverse/stall/shift state, brake lamps, steering input and rack angle, clutch, throttle after traction control, ABS and TC activity, sound observers (Powertrain.gd's `sound_*`), stranded timer, and per wheel: contact, load, slip ratio and its peak, slip angle, grip use and combined grip use, angular speed and accumulated spin angle, suspension length, steer angle, inclination, tyre forces, surface grip, ABS pressure, contact point. |

### Where the forces are computed

Chaos ticks asynchronously at a fixed step (`Config/DefaultEngine.ini`: `bTickPhysicsAsync=True`, `AsyncFixedTimeStepSize=1/360 s`). Before every step, `FOsdsVehicleSimCallback::OnPreSimulate_Internal` (a `Chaos::TSimCallbackObject`) runs on the physics thread:

1. read the particle (`FRigidBodyHandle_Internal`: position, rotation, centre-of-mass velocity, angular velocity, centre of mass) and convert to SI;
2. apply pending gearbox commands and the latest controls; run a bench driver if one is installed;
3. cast the four suspension rays (`UWorld::LineTraceSingleByChannel` on `GroundTraceChannel`, the owner ignored; the same physics-thread query Epic's Chaos Vehicles make);
4. step the model over the interval, splitting it into wheel/driveline substeps no longer than `MaxWheelSubstepSeconds` (1/360 s);
5. add the summed force and its torque about the centre of mass to the particle (`AddForce`, `AddTorque`), converted to Unreal units;
6. publish telemetry.

`OSDS.Vehicle.Chaos.ForceIntegration` proves the boundary: a known SI force and torque applied this way for 360 steps gives exactly `F·t/m` and `τ·t/I` (within float precision, 1.4e-6 of 0.55 m/s), one callback per step, every step the fixed interval. `OSDS.Vehicle.Determinism` runs the same launch twice and compares 22 state values bit for bit (all equal). That holds for a single-threaded solver with the controls applied by a physics-thread driver (`SetPhysicsThreadDriver`), as the benches do. The bench world runs a plain `AGameModeBase` (set in its world settings before play): with the project's `OsdsGameMode` the test world started the drive, streamed the Ocean Drive tiles onto the pad on worker threads, and the skidpad car ran into whatever had landed at a wall-clock moment, which made `Convergence.mustang65`'s 720 Hz reference read 0.686–0.706 g. The determinism test now runs the whole CarTrack (launch, stop, restart and skidpad) twice, and every CarTrack run fails if the car stops harder than 5 g (it hit something). Controls set from the game thread are picked up by whichever physics step runs next, so with Chaos on its own threads the step on which a pedal change lands can differ by up to a game frame between runs; replays and anything that must reproduce step for step drive the car from the physics thread.

### Far race cars

`OsdsFarPhysics.h`: a race car with no car and no wall near runs its own model once every three steps, over the time of all three, and the force is held for them. The body, its contacts and the lap clock stay at 360 Hz. The player's car, a car near another car or a wall, on a kerb, under 5 m/s, or just touched, runs on every step. A change of rate waits for the held steps to end, so no time is counted twice in the heat, the fuel or the push. The 120 / 360 Hz row below is the evidence that the model gives the same car at that rate. The look for a wall ahead follows the car's own turn, so the outer wall of a banked turn does not keep a car at the full rate. The game log says every 10 s what it costs (`PHYSICSCARS`): `physics` is the whole step, the solver too (`OsdsPhysicsClock.h`), and `models` the cars' own models only. The mark of #284, under 0.35 with 12 cars, is for `physics`: run the 12-car Bristol race with the switch at 0 and then 1. At 0 it should read near the 0.58 of the 4.3 speed review; if not, the two measures differ, so take the review's own (the CSV profiler). If 1 misses the mark, `osds.Vehicle.FarRays 1` gives far cars one ground ray a tyre instead of three. Switch: `osds.Vehicle.FarPhysics` (2 puts every car on it, for tests). Tests: `OSDS.Vehicle.FarPhysics.*`.

### Why 360 Hz

Godot evaluated contacts, loads and slip angles once per 60 Hz tick and integrated wheels and driveline in six 1/360 s substeps. In Unreal everything runs at 360 Hz. `OSDS.Vehicle.Convergence.<car>` runs CarTrack at five rates:

| Rate (body / wheels) | roadster 0–60 · 70–0 · skidpad | Sixties Convertible | Mid-Engine V8 |
|---|---|---|---|
| 60 / 360 Hz (Godot's scheme) | 7.99 s · 172.9 ft · 0.884 g | 9.01 s · 265.2 ft · 0.699 g | 3.47 s · 151.7 ft · 1.025 g |
| 120 / 360 Hz | 7.99 · 172.4 · 0.884 | 8.94 · 264.0 · 0.698 | 3.47 · 150.7 · 1.024 |
| 240 / 480 Hz | 7.98 · 172.0 · 0.884 | 8.95 · 263.7 · 0.698 | 3.46 · 150.0 · 1.023 |
| **360 / 360 Hz (shipping)** | **7.97 · 171.9 · 0.884** | **8.95 · 263.6 · 0.698** | **3.46 · 150.1 · 1.024** |
| 720 / 720 Hz | 7.97 · 171.8 · 0.884 | 8.94 · 263.4 · 0.698 | 3.46 · 149.6 · 1.021 |

(Sixties Convertible with its Unreal brake calibration; see `docs/cars.md`.) From 360 to 720 Hz no result moves by more than a fifth of its calibration band (the test's gate), so 360 Hz is converged; 240 Hz would nearly do, but 360 Hz keeps the wheel substep the cars were calibrated with and leaves margin for curbs and the Mid-Engine V8's stiff springs. The vehicle's own physics-thread work measured 21–34 µs a step on the target i9-10885H (four traces included), about 8–11 ms of CPU per simulated second per car, around 1 % of one core. A whole bench (engine tick included, single-threaded) runs 15–20 times faster than real time.

Two Godot behaviours turned out to depend on the step and were fixed in the port rather than copied:

- The clutch caps its coupling at the torque that closes the slip gap in one substep. In first and second gear that cap binds below `clutch_stiffness`, so it is part of each car's calibrated launch; it is now evaluated at the calibration substep (1/360 s) instead of the actual one, which keeps launches identical at every rate (0–60 at 720 Hz moved 0.03 s before).
- Godot's 60 Hz contact step let the Mid-Engine V8's left and right loads swap every tick during its traction-controlled launch (a numerical roll oscillation that cost traction); at 120 Hz and above it is gone and the car reaches 60 mph in 3.46 s instead of Godot's 3.55 s (target 2.8 s, a stated open item).

The port also found a bug in the first Unreal helper: the anti-roll bar rate returned 0 for any bar whose second moment of area is under `UE_DOUBLE_SMALL_NUMBER` (1e-8 m⁴), which is every bar under about 21 mm, including the roadster's 11 mm rear bar. That shifted the roll stiffness forward and cost the roadster 0.022 g on the skidpad; `OSDS.Vehicle.Model.SuspensionPreload` now checks both bars against CarSuspension.gd's formula.

### Who owns the body

The movement component owns the root body's Chaos particle and mass properties:

- When the body's physics state is recreated (collision switched off and on, a re-register), the old particle is queued for deletion. The component listens to `OnComponentPhysicsStateChanged`: on *destroyed* it stops stepping the old particle at once, on *created* it configures the new one. Before this, the physics thread kept the old pointer and crashed on its next step (use after free); `OSDS.Vehicle.Chaos.BodyOwnership` recreates the body mid-drive.
- Anything that makes the game thread recompute the body's mass properties (welding an attached collider into the body, rescaling it, a mass override or physical-material change) would swap in a uniform box's mass, centre and inertia. The physics step compares the particle with the car's values every step and puts them back, logs a warning the first time, and counts it in `MassPropertyRestores` (telemetry; should stay 0). The game-thread copy of the particle keeps the recomputed values until the car is set again, so read mass from the car definition, not from the body. Presentation meshes attached to the pawn should have collision off: a welded collider also changes the body's collision shape, which the restore does not undo.
- Lock order is vehicle lock, then physics scene lock: the physics step holds the vehicle lock across its four scene queries. Never call the vehicle's setters while holding a physics scene write lock.

### Interface for the driving shell

On `AOsdsVehicle` (and the movement component), all game-thread calls:

- `SetThrottle(0..1)`, `SetBrake(0..1)` (in automatic, below 0.45 m/s the brake pedal selects reverse and drives, as in Godot), `SetSteer(-1..1, bFromThumbstick)` (+ right; a thumbstick gets Godot's centre shaping and rates), `SetHandbrake(bool)` (rear parking brake), `SetClutch(0..1)`, `ShiftUp()`, `ShiftDown()`, `ToggleManual()`; on the component also `SetFullBrake`, `SetManualTransmission`, `RequestEngineStart`, `SetSteeringAssist` (assisted for keys and sticks, off for a real wheel), `ResetVehicle`.
- `ResetAt(GroundLocation, YawDeg)` puts the car on its wheels, stopped (Powertrain.gd `restart`).
- `GetVehicleTelemetry()` / `GetTelemetry()` return the last physics step (fields above). Manual gear refusals arrive as `LastGearMessage` ("Hold the clutch to change gear", "Stop before changing direction", "Speed is too high for that gear").
- `SetPhysicsThreadDriver(TFunction)` runs code on the physics thread before every step with the model, body and controls (benches, replays, autopilots).

Controls set on the game thread reach the physics thread on its next step; telemetry is at most one game frame old. `OSDS.Vehicle.Interface` drives a car through this interface only, with Chaos on its own task-graph threads as in the game: launch and upshift, steering right (rack, road wheels, load transfer and yaw all to the right), braking to a stop without ever selecting reverse, manual neutral/clutch/first gear and a stall-free clutch release, the handbrake holding, and a reset.

### Not yet done

- Surface grip comes from `FOsdsGroundHit::SurfaceGrip` (1.0 on the bench); the world stream needs to supply Godot's per-tile wheel grip and road roughness (`RoadProfileM`, `RoadProfileRateMps` are in place).
- Contacts are rays as in Godot; a wheel-radius sphere cast for curbs and potholes, and an aligning moment for force feedback, are next.
- The ground query reads the game thread's scene-query structure from the physics thread, as Chaos Vehicles do; streamed road collision must therefore be in place before the car reaches it (the world stream's job).
- Packaging: the car files (`data/cars/`) and calibration overlays (`Content/Vehicle/Calibration/*.json`) are loose JSON, which a cooked build does not stage by default; a packaged build needs them added to `DirectoriesToAlwaysStageAsNonUFS` (or moved into assets), or the Sixties Convertible loses its overlay. `OSDS_CALIBRATION_DIR` is read in development builds only.

## Real-world streaming

Source: `Source/OSDS/{Public,Private}/{Atlas,World}/`.

The streaming layer turns the atlas helper's tile documents into the drivable
place around the car. The Godot client (`godot-final:game/Drive.gd`, `WorldTile.gd`,
`RoadSurface.gd`, `Kerbs.gd`, `LaneMarkings.gd`) and the helper
(`helper/road-grade.mjs`) are the behavioural reference; the design choices
and their reasons are ported, not reinvented.

### The helper contract

- `helper/atlas.mjs <command> <cache> <args...>` prints one JSON document on
  stdout (last line) and exits 0; a failure prints its message on stderr and
  exits 1. Commands used here: `tile <x> <y>` (zoom-16 tile: `h` heights on a
  `grid` (64 for bundled, 128 for live v2 data), `road_grade`, `roads`,
  `road_surface` (v2), `bridges` (v2), `pedestrian`, `buildings`, `land`,
  `pois`, `aerial_key`, `crowns`) and `aerial <x14> <y14>` (fetches the
  zoom-14 photograph `a-<x>-<y>.jpg` into the cache). The other commands
  (search, roofs, canopy, weather, ...) are reachable through the same client.
- Coordinates in every row are tile units (0..1, north-west origin, y south).
  Road rows are `[class, oneway, name, points, width m, surface?, "bridge"?]`.
- The helper owns the network, rate limits, retries, provenance and its
  5 GiB source cache (2, 10 or 20 in Settings) under %LOCALAPPDATA%/OSDS/map-cache. Older imagery goes before road vectors and terrain heights. Active downloads and recent handoffs can temporarily exceed the budget. The Unreal client also requests aerial imagery.
- Offline start: `data/tiles/<x>_<y>.json` holds the 24 Miami Beach tiles and
  `data/tiles/aerial/a-*.jpg` their photographs; a bundled tile is always read before
  the helper is asked.

### Atlas client (`Atlas/OsdsAtlasClient`)

One helper process per request on its own worker thread; at most
`MaxConcurrent` (2) run, the rest queue. Each request has a timeout; timeout
and `Cancel()`/`CancelAll()` kill the process tree. Results are typed:
`None`, `NotConfigured`, `LaunchFailed`, `Timeout`, `Cancelled`, `ExitCode`
(stderr kept), `EmptyOutput`, `MalformedOutput`. Issuing work returns at once
with a future; nothing blocks the game thread. The helper is found as in the
Godot client: `OSDS_MAP_HELPER`, then `<project>/tools/atlas(.exe)`,
then beside the game binary, then Bun running `helper/atlas.mjs`. The cache
is `<user settings>/OSDS/map-cache` (`OSDS_MAP_CACHE` overrides).

### Frame and floating origin (`World/OsdsGeo.h`)

Unreal X = east, Y = south, Z = up (centimetres): facing east, south is on
the right, so this is Unreal's own handedness with no mirroring. A drive has
one origin tile and one tile size (the Mercator scale at the start latitude,
`Drive.gd scale_at`); a tile's actor sits at `(tile - origin) * size`. When
the focus is more than `RebaseDistanceM` (2 km) from the origin, the origin
moves to the focus tile, every tile actor moves by whole tiles and
`AOsdsWorldStreamer::OnRebased` broadcasts the offset so the car,
cameras and traffic move with it.

### Tile lifetime (`FOsdsTileManager`, `AOsdsWorldStreamer`)

The 3 x 3 ring around the car's tile is wanted, best first by the Drive.gd
score (40 % distance from the car, 60 % from where it will be in 5 s); tiles
beyond the ring plus one are retired; at most 2 build at once and never two
edge neighbours together (see seam contracts). Every job carries the
generation of the place it was started for and a serial: a result for an
older place, a tile no longer wanted or a superseded job is dropped. A
failed tile waits 15 s. Tiles are read and built on worker threads (a helper
result is parsed and built on the thread pool, never in the future's
continuation, which can run on the game thread); the game thread installs one
finished tile per frame (mesh sections, collision, materials). Collision is
cooked asynchronously, so a tile is drawn a few frames before it can be hit:
`AreTilesReadyAround` only reports a tile once a trace through its centre hits
its collision, so a car placed after it lands on the road. Tiles of one
zoom-14 photograph that build together run the helper's `aerial` command
once; the others wait for that file.

### Finished tiles on the disk (`World/OsdsSavedTiles`)

A tile is built once and then read. After `OsdsTileBuilder::Build` a worker copies the result (`ToBytes`) and a background task packs and writes it; at the next visit `AOsdsWorldStreamer::Launch` reads it before it asks the map helper for anything.

- **Kept:** ground, roads and seam ends, every mesh layer, buildings, placements, signs, the mask, grass and the building plans. **Made again on loading** by the same code as in a build (`OsdsTileBuilder::MakeDrawn`): the graphics card's buffers, mip chains, road faces, the oval's frame. **After loading, as after a build:** road history, the Brush, photographs.
- **The name of a file** holds the tile, a hash of its size, track and look (changed `osds.World`, `osds.Track`, `osds.Ground` and `osds.Lumen` variables, switches, month, usable models) and a stamp of the game's own binary and data files. An update makes another stamp; `RemoveOld` deletes the old files at the next start.
- **Checks:** a hash over the header and each 4 MB chunk. A file that fails is deleted and the tile is built.
- **Not used, and built again,** when it is over 30 days old (1 day if a provider did not answer), a photograph has come since, the area's prior changed, or its road ends miss those of a neighbour that stands by over 2 cm. The log says which.
- **Space:** shares the player's limit with the sharpened pictures, least recently driven first, at the start and after every 32 saved tiles. **Clear saved places** clears both.
- **One size for a town:** a drive's tile size is that of the middle of its band of 16 tile rows (`OsdsGeo::DriveTileSizeMetres`), at a track the track's own, so two starts in one town share files.
- **Cost** (2026-12-24, no window, no pictures, PC shared with other builds): nine Miami Beach tiles stand after 26.9 s built and 6.4 s read; the build part is 4848 ms a tile against 335 ms. A full town tile is 12 to 25 MB on the disk, so 5 GB holds about 200 to 400 of them if no sharpened picture is there. Packing and writing take 110 to 600 ms on a background task, the copy before it 20 to 150 ms on the tile's worker.
- **Tests:** `OSDS.World.SavedTiles.*`. `SameTile` compares every byte and what is made again; `SecondVisit` goes through the streamer; `Places` does the same for any US places in `OSDS_SAVED_TILES_AT="lat,lon;lat,lon"`.
- **A new member** of a kept struct stops the compile in `OsdsSavedTiles.cpp` (`OSDS_KEEP`) until it is kept there too.

### Roads (`World/OsdsRoadNetwork`)

1. Pieces in tile metres; ends on the tile edge are exact, and they are
   never chained to another piece there (they continue in the neighbour).
2. Chains through junctions (the straightest pair joins; road-grade.mjs).
   A small closed ring (a cul-de-sac bulb) becomes a paved pad.
3. Plan view: each mapped vertex is filleted (edge-authority's
   `chainVertices`: at most 1 m off a gentle bend, a radius the whole
   cross-section can follow on a sharp one), then a local-linear smoothing
   (sigma 4 m) removes the 0.6 m quantisation of zoom-14 vector tiles. A bend
   the fillet cannot round, or a sharp joint between pieces, is a corner:
   the ribbon ends and the next begins, each running on by its half width.
4. Profile: robust Gaussian local-linear fit of the ground under the
   centreline (sigma 16 m, one Tukey pass), 2 % crown, superelevation from
   curvature on 60/90 km/h classes (AASHTO, halved for side friction, <= 6 %).
5. Seams: a road end on a tile edge either takes the **seam contract** of the
   already built neighbour (point, direction, width and the three
   carriageway heights, blended in over 10 m) or, on the first tile, is lifted
   just clear of the shared ground across its width. The two tiles of a seam
   therefore build one cross-section, whichever came first. Bundled and
   streamed tiles come from different zoom-14 vector tiles whose lines cross
   a shared edge 0.2-0.3 m apart; without contracts the curbs stepped.
6. Junctions: ribbons are joined major first. Where a lower ribbon overlaps
   one already built, its stations are refined to 0.5 m and all five
   carriageway columns take that surface (and stay under its edge just
   outside it), fading back to its own profile over 15 m. Pinned seam ends
   are never moved by a join.
7. Beyond the paved edge: curb and gutter with a sidewalk where a mapped
   sidewalk or footway runs alongside (18 in gutter, 6 in face, sidewalk
   draining 2 % to the street), a paved edge in town, a gravel shoulder in the
   country, each with a skirt. A side stops where another carriageway crosses
   it (junction corners, driveways), found to 3 cm by bisection, with an end
   cap on the curb.
8. Markings (MUTCD Part 3 as in LaneMarkings.gd, with US default lane
   counts): double yellow centre lines on two-way major roads, broken white
   lane lines (3.05 m / 12.2 m, anchored to the world along a canonical
   direction so dashes run on across seams), white and yellow edge lines on
   arterials; none on local streets. A stripe stops where a higher road or a
   road passing through crosses it, and carries on across a T.

### Terrain, water, buildings (`World/OsdsTileBuilder`)

- Terrain: the tile grid upsampled to ~2.2 m (exact on the helper's
  triangles, so seam vertices equal the neighbour's). Every vertex under a
  paved footprint sits 8 cm under its lowest surface and the ground fades
  back to the elevation model over 6 m. Seam vertices always keep the shared
  ground.
- Water: open-water polygons lower the ground inside them; a water surface
  at mean sea level (NAVD88 - 0.1 m) for the sea, the low ground of the
  polygon for lakes. Pools are shaded through the land-cover mask.
  The water layer keeps its source tags (`intermittent`, `tunnel`) and
  `World/OsdsWater` gives each polygon a reason code: open, sea, pool,
  intermittent (dry most of the year: a seasonal pond, a playa, a wash, a
  flood basin) or culvert. Only open and sea are drawn; the others keep the
  ground's own cover, the safe look when the data says the water is not
  always there. `-OsdsScanView` also writes `Saved/Scan/view/<x>_<y>-water.png`
  (blue open, dark blue sea, cyan pool, amber intermittent, magenta culvert)
  and logs a `Water view` line with the counts. The water test places in
  `data/test-places.json` are us-tucson-az (a wash), us-primm-nv (a playa),
  us-lasvegas-nv (a detention basin) and us-madison-wi (a lake all year).
- Buildings (`World/OsdsTileDetail::BuildBuildings`): footprints and
  heights from the tile, walls, parapets and flat roofs, with recipes by
  region. In the Miami Beach Architectural District, Art Deco hotels get
  porches, awnings, eyebrows, speed lines and neon; most round their street
  corners (Streamline Moderne, `RoundCorners`) so the eyebrows wrap them, and
  the main front (on the bigger street at a corner) carries one of three
  tower forms: a stepped central tower, three pylons with flagpoles or twin
  fins. Elsewhere the place graph's recipes (`recipe:house`,
  `recipe:main_street`, `recipe:downtown`) shape them: houses under hip or
  gable roofs with eaves, Main Street brick blocks with a cornice and a belt
  course, downtown towers in glass curtain walls with mullions and
  spandrels; each detail reads the graph's chance (`detail:pitched_roof`,
  `detail:tile_roof`, `detail:cornice`, `detail:curtain_wall`). Wall colours
  come from the graph, else the Godot client's 12 common US exterior paints
  and 4 brick colours. Windows, shopfronts and the rooms
  behind them are drawn by the building shader.
  New in 2.0.4: after a tile is built, the streamer runs the helper's
  `buildings` command for it, which adds measured heights, building use and
  storey counts from Overture Maps and the USACE National Structure
  Inventory, and mapped roof shape, wall colour and material from
  OpenStreetMap (via Overture). Supported mapped roof shapes (flat, gabled,
  hipped) replace the guessed roof.
- Signs: every named place in the tile's `pois` with a sign-worthy kind
  (`SignStyleFor`: hotels and bars in neon, shops, restaurants and offices in
  painted letters) is matched to the footprint it stands in (or the nearest
  within 12 m) and signs that building's street edge nearest it: a hotel up
  its central tower letter over letter, on the parapet or over the porch; a
  shop on the fascia or its awning's valance. `SignText` drops branch and
  area tails ("Cardozo Hotel South Beach" -> CARDOZO). Each sign is a
  `UTextRenderComponent` (distance-field Roboto) in the Signs layer's
  material, narrowed to the room it has.
- Ground mask (1024 px per tile): vegetation, sand, paved paths, water.

### Materials and textures (`World/OsdsWorldResources`)

One HLSL node per surface (ground, asphalt, concrete, paint, water, building)
built in code; `-run=OsdsBuildWorldMaterials` saves them under
`/Game/World/Materials` for cooked builds, and an editor build creates them
in memory when the assets are absent. Detail is world-anchored: local
position plus a per-tile anchor (`tile * size mod 64 m`), so textures run on
across seams without half-precision UV loss. Ground: the aerial photograph
with its highlights compressed toward street-level albedo, modulated by the
Godot client's detail photographs per land-cover class (`data/art/ground/grass-detail.jpg`,
`data/art/ground/mineral-ground.png`: Poly Haven Grass Ground and Sandy
Gravel 02, both CC0). Asphalt: Poly Haven Asphalt Floor
normalised to an aged-asphalt albedo with a luminance bump. Water: six
directional waves, F0 0.02.

### Running it

- `-OsdsWorld` starts the bundled Miami Beach drive; `-OsdsStart=lat,lon`
  starts elsewhere (helper and network needed).
- `-OsdsPreview=ocean,collins,aerial,top,seam,drop` adds a capture rig
  (sun, sky, clouds, sky light, fog when the map has none), captures to
  `Saved/Screenshots/OSDS/` and quits; `drop` drops a 1000 kg box on
  Ocean Drive and logs where it rests.
- Gameplay code: `GetWorld()->GetSubsystem<UOsdsWorldSubsystem>()->StartDrive(lon, lat, title)`,
  then `AOsdsWorldStreamer::SetFocus(carLocation, carVelocity)` each frame,
  `SurfaceHeightAt`, `FindRoadPose`, `OnRebased`.

### Tests (`OSDS.Atlas.*`, `OSDS.World.*`)

| Test | Proves |
|---|---|
| `Atlas.ProcessResults` | valid JSON, malformed, empty, exit code, timeout (< 5 s), missing helper, not configured |
| `Atlas.AsyncQueue` | issuing never blocks, at most 2 processes, queued and running jobs cancel promptly |
| `World.TileMath` | lon/lat <-> tile <-> world round trips at six US places, rebasing keeps positions, Drive.gd tile size |
| `World.TileParse` | bundled tile parses; malformed documents fail with the field named |
| `World.OfflineStart` | the 3 x 3 ring of the bundled start streams with the helper switched off; Ocean Drive found, its surface height agrees, and a trace at the spawn pose hits the road itself, no fallback slab, as soon as the ring reports ready |
| `World.SeamContinuity` | all 24 bundled tiles built as a drive builds them: terrain, road heights and road edges equal across every seam (0.0 mm), every crossing road matched |
| `World.RoadCollision` | collision under every carriageway vertex, equal to the drawn surface within 1 cm for 99.5 % |
| `World.RoadEdges` | straight roads build straight edges (< 1 mm), sharp corners turn smoothly, no back-and-forth kink over 8 deg on a public road edge (16 deg on service ways); 10 smaller kinks remain, 9 of them on public roads (Alton Road, 6th Street, Washington Avenue, Jefferson Avenue, 16th Street; worst 7.7 deg), the worst one (15.8 deg) on a service way |
| `World.StaleJobs` | older places, tiles left behind and superseded jobs are rejected; retries wait; resident tiles stay bounded |
| `World.Rebase` | in a live streamer, a car past the rebase distance moves the origin once by one whole tile; tile actors, the car, the ground height and the collision under the car move together |
| `World.BuildDeterminism` | the same tile with the same seam contracts, built twice concurrently, gives bit-identical geometry |

### What it looks like (10 November 2026, Cinematic scalability, preview rig lighting)

- [Ocean Drive from the driver's seat](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal-world-ocean.jpg)
- [Collins Avenue](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal-world-collins.jpg)
- [Ocean Drive and Lummus Park from 70 m](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal-world-aerial.jpg)
- [Ocean Drive crossing a tile seam, from 35 m](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal-world-seam.jpg)

Against photographs of Ocean Drive the road surface, curbs, sidewalks and
markings read right; the place does not yet: no palms or street trees, no
parked cars, signals or street lights, massing buildings with a uniform
window grid instead of the Art Deco facades (their colours come from the
general US palette, so Collins Avenue shows red brick that South Beach does
not have), and a 2 m/px photograph as the ground. The ocean, Collins and
aerial views were recaptured on 11 November after the palette change; the
seam view is from 10 November. The seam view shows the road, curb and sidewalk running straight
across the tile edge; the line in the ground there is where two zoom-14
aerial photographs of different tone meet.

### Known gaps

- Bridges (`bridges`, v2 decks) are not built yet; bridge roads are left out.
- Live v2 tiles: `road_surface` profiles are not used directly (the ribbon fits
  the benched `h` grid the helper conditioned to the same profile).
- No trees, street furniture, signals or traffic; buildings are massing only.
- Tile builds take 1-9 s on a worker thread (junction refinement and terrain
  conditioning dominate); fine at driving speed, worth profiling.
- Packaged builds need `data/` and the helper staged.
- A seam's exact position follows build order: the tile built first keeps its
  own road ends (the two vector tiles disagree by 0.2-0.3 m) and the later one
  takes them, so the same place can differ by that much between drives.
- The sea surface is NAVD88 - 0.1 m everywhere (east-coast mean sea level);
  on the Pacific coast mean sea level is closer to NAVD88 + 1 m.
- Surfaces carry no physical materials yet: asphalt, concrete, terrain and
  buildings have the same friction for the car's tyres.
- Each collision section (terrain, asphalt, concrete, buildings) restarts the
  asynchronous cook, so a dense tile cooks up to four times on a worker thread.
## Place knowledge graph

Source: `Source/OSDS/{Public,Private}/Knowledge/`.

Decides which real details go on each building, anywhere, from facts and a data file of rules (`data/knowledge/place-graph.json`). Full description: [place-graph.md](place-graph.md).

- `OsdsPlaceGraph` (pure): fact sets, the rule parser, forward chaining (noisy OR, suppression), neighbour spread, `BakeTile` (one `FOsdsBuildingPlan` per building: style, year, architect, palette, wall colour, wear, `P("detail:x")`).
- `OsdsPlaceFacts` (pure): Overpass and Wikidata queries, parsers, merge by Wikidata id, per-tile cache (`data/knowledge/places/`, then `Saved/Knowledge/places/`).
- `UOsdsPlaceGraphSubsystem`: fetches open data two tiles ahead, turns live feeds into `live:*` facts every 5 s, keeps the baked plans (`OsdsPlaceHub`), the co-driver card, console `OSDS.Knowledge.Explain|Live|Report`.
- Consumers: `OsdsTileDetail::BuildBuildings` (recipe, detail chances with the old values as defaults, colours, wear), `AOsdsHUD::DrawPlaceCard`.
- Tests: `OSDS.Knowledge.*` (rules, open-data parsers, bake, bundled Ocean Drive, place card).

## Car presentation (the car you see)

Source: `Source/OSDS/{Public,Private}/Presentation/`, `Content/Vehicles/`.

The visible car: the downloaded Sketchfab model of each car, fitted to the car's data, cut into moving parts and drawn with physically based materials. It replaces `godot-final:game/ModelRig.gd`, `CarBody.gd` and the material parts of `CarFinish.gd`. Physics never reads anything from here.

### Pipeline

1. **glTF in at runtime** (`OsdsGltfModel`). A small, strict glTF 2.0 reader loads `scene.gltf` + `scene.bin` (or `.glb`) with every node transform applied, in glTF's own space. Unreal's Interchange glTF importer was not used: it is an editor import that writes `.uasset`s, and the rig needs the raw triangles anyway. The glTF stays the only source of truth, so nothing binary has to be merged.
2. **Rig** (`OsdsCarModelRig`), a port of `ModelRig.gd` plus the `cars/rig-infra` steering-wheel search, working in the Godot vehicle frame so it can be compared line by line:
   - upright check; wheels by node name (`Front Left Wheel`, `wheel_fl` …) or by the four ground-contact patches, refined from the tyre surfaces (new) so the hub sits at the tyre's true centre and the model's real tyre radius is measured;
   - front/back from the named wheels, else `data/art/traffic/manifest.json`'s `flip` when the model has an entry there, then the rear lamps overrule it (new: a model whose red lenses sit at the front end is turned round; the roadster has no manifest entry and is placed by its lamps alone);
   - uniform scale to the car's wheelbase, then (new) a lateral fit so the model's mean track equals the car's (applied for misses of 1.5–10 %);
   - static ride: hubs at `mount_height_m - static_length_m`;
   - wheel cut by **connected parts** wholly inside a tyre cylinder (a suspension arm that reaches outside stays on the body); off-axis parts inboard of the wheel's centre plane, or parts with the caliper role, become the non-spinning **upright** (calipers steer and travel but do not spin);
   - badges: by name (`badge|logo|emblem|brand|invisible|unimportant`), by profile box, and (new, general) by shape and place — a small, thin, detached part on the centreline of the nose or tail, or a small part of another material on a wheel's axle at its outer face (centre-cap logo). Lettering off the centreline (the roadster's `MX-5` and `mazda` on the tail panel, the Sixties Convertible's `FORD`) needs a profile box;
   - role areas (profile boxes, new): parts wholly inside a box take another role through a copy of their author material, for models that draw several surfaces with one texture atlas (the Sixties Convertible's tail-lamp lens segments, so its brake lamps light);
   - reversing lamps (new, general): white lenses (`lamp_front`) behind the axles are reversing or plate lamps and become unlit clear glass, so they do not light with the head lamps;
   - steering wheel: by name, else by geometry (a flat closed ring of 0.24–0.48 m across in the driver's half of the cabin — the side of the car data's driver eye, so right-hand-drive cars work too — facing fore/aft), else (new) by fitting circles to arcs of a rim modelled in pieces; when only the rim was found, the spokes and hub welded to the column are cut out in the wheel's disc;
   - output in Unreal axes: X forward, Y right, Z up, centimetres, origin midway between the axles at the physics body origin. The axis change keeps glTF's counter-clockwise front faces as Unreal front faces (checked with two-sided materials, whose facing sign turns the shading normal).
3. **Meshes** (`OsdsCarAssets`): one transient `UStaticMesh` per part (body, 4 wheels, 4 uprights, steering wheel), glass and lenses in a separate non-Nanite mesh. Editor builds run the full mesh build with **Nanite for parts over 20 000 triangles** (the 1.1 M-triangle roadster body), MikkTSpace tangents and the author's normals; the result is cached in the DDC by content hash, so later starts take seconds. Cooked games take the fast runtime build (no Nanite). Built cars are cached per process and shared between instances.
4. **Materials** (`OsdsCarMaterialLibrary`): three master materials generated from C++ — a two-sided clear-coat surface, its masked twin, and thin-translucent glass — each around HLSL custom nodes. Roles (`OsdsCarMaterialRoles`: paint, glass, chrome, wheel alloy, tyre, brake disc, caliper, grained plastic, interior plastic, cloth, leather, carpet, lamps, gauges …) are guessed from author material names and overridden per car. Surface detail is procedural in each part's own space, so it moves with the part and needs no UVs:
   - paint: a cellular field of 0.55 mm flakes tilts the **base-coat normal under a smooth clear coat** (`r.ClearCoatNormal=True`), orange peel tilts the coat; flakes fade into base roughness below a pixel;
   - pebble grain on plastics, leather grain, cloth weave, brushed metal, lathe marks and rusty edges on brake discs, rubber grain and road dust on tyres, procedural asphalt for the stage;
   - glass is thin translucent with coloured transmittance (faint green laminated glass, red/amber lenses) and Fresnel reflection; lamp lenses glow in nits (red channel: tail 300, brake 6000) in a near-pure linear red, since signal red lies outside the sRGB gamut and any green or blue tone-maps a bright lens to salmon.
   The editor builds the masters in memory on first use, so a code change is never hidden by a stale asset; `OSDS.SaveCarMaterials` writes them under `/Game/Vehicles/Materials` for cooking.
5. **Component** (`UOsdsCarPresentationComponent`, actor `AOsdsCarPresentationActor`).

### Interface for the vehicle pawn

```cpp
// Implement on the pawn or movement component:
class IOsdsWheelStateProvider { virtual bool GetCarVisualState(FOsdsCarVisualState& Out) const = 0; };

UOsdsCarPresentationComponent* Look = CreateDefaultSubobject<UOsdsCarPresentationComponent>(TEXT("Look"));
Look->SetupAttachment(Body);              // identity: the physics body origin, Unreal axes
Look->InitializeForCar(TEXT("nb1999"));    // blocking on a car's first build
Look->SetWheelStateProvider(this);         // polled every frame in TG_PostPhysics
```

`FOsdsCarVisualState` per wheel (FL, FR, RL, RR): `SteerAngleRad` (+ left), `CamberRad` (+ top outboard), `SpinAngleRad` (+ rolling forward; keep it wrapped to one turn, since a float accumulated over a long drive loses the precision a spinning wheel needs), `SuspensionTravelCm` (+ bump); plus `bBrake` and `bLamps`. The component polls the provider on the game thread in `TG_PostPhysics`: a provider fed from the physics thread must hand over a copy of the last completed step (no reads of live physics-thread state). Part components get unique names, so one actor can carry several cars and a car can be re-initialised. The steering wheel turns by the mean front steer angle times the car's overall `steering_ratio` (anticlockwise for a left turn as the driver sees it). `GetStaticHubLocation`, `GetDriverEye` and `GetSteeringWheelRestTransform` give the cockpit camera and HUD what they need. `GetHeadLampLocations` gives the vehicle its low-beam origins: per side, the centre of the head-lamp lens surfaces ahead of the front axle, keeping only the top 22 cm so bumper fog lamps that share the lens material do not pull it down (`OsdsCarModelRig::HeadLampCentresCm`; roadster 61.8 cm over the ground at ±54 cm, Sixties Convertible 62 cm, Mid-Engine V8 66 cm). The sign conventions are pinned by `OSDS.Presentation.Component.Conventions`.

### Data: `Content/Vehicles/CarPresentation.json`

Per car id: `model` (glTF path), `credit`, `steering_ratio` with its source, `paint` (name, sRGB base, metallic, base roughness, flake, clear-coat roughness, orange peel, source), `roles` (author material → role), `tints` (role → colour), `badges` (brand notes, or `{note, material?, box}` in the Unreal vehicle frame, metres), `role_areas` (`{note, role, material?, box}`), optional `up` (the file's side that is up, `+y` to `-z`; unset, the wheels decide), `flip`, `fit_track`, `auto_badges`, `hide_pattern` and a `steering_wheel` override (`node`, or `centre`/`axis`/`radius`, or `none`). `steering_wheel.parts` (`{materials, box}`) declares the wheel's mesh islands: every connected part made only of those materials and lying wholly inside the box. With `parts` or `node`, exactly those triangles turn; with neither, the rig guesses them from a disc around the rim, which can split a wheel, so every Drivable car declares one (`OSDS.Presentation.Rig.DrivableSteeringWheels` checks the result).

### Turntable

`OsdsTurntableGameMode` on `/Engine/Maps/Entry` (or the `OSDS.Turntable [ids|all] [dir]` console command in any world) lights an outdoor stage — physical sun 42° up and 215° from the nose as in the Godot taste test, sky atmosphere, volumetric clouds, real-time sky light, procedural asphalt — sets scalability 4 with Lumen GI and reflections, and photographs each car from eight angles plus the driver's seat, a wheel close-up, a steered front three-quarter, the steered cockpit and a braking rear three-quarter. Shots and `report.txt` (rig log, build time, mean frame time) go to `Saved/Screenshots/Turntable`. See `docs/unreal-building.md` for the command line.

### What it looks like (turntable, 11 November 2026)

- [1999 roadster, front three-quarter](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal-nb1999-front-34-left.jpg)
- [Sixties Convertible, front three-quarter](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal-mustang65-front-34-left.jpg)
- [Mid-Engine V8, rear three-quarter](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal-meridian-z-rear-34-left.jpg)
- [roadster wheel: tyre, alloy, disc and caliper](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal-nb1999-wheel.jpg)
- [Sixties Convertible cockpit with the wheel turned for 8 degrees of road-wheel lock](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal-mustang65-steer-driver.jpg)

### Tests

`OSDS.Presentation.*`: glTF loading of all three models; the rig for each car (wheelbase, hubs, track and tyre within tolerance of the car data, wheels centred on hubs, steering wheel ahead of and below the eye, rear-lamp surfaces present and behind the axles, white head-lamp lenses ahead of them, badge removal); role guessing; component conventions; building and posing the Mid-Engine V8 in a world.

### Known gaps (review, 11 November 2026)

- Lit lamps glow evenly over the whole lens: there is no reflector or bulb structure in the glow, so the roadster's brake lamps read as a flat red oval at close range.
- Shots dominated by shade (the wheel close-up, the cockpit) come out strongly blue: the shade is lit by the blue sky and Unreal has no automatic white balance. A real phone photo of the same scene would be white-balanced. Lighting and camera belong to the rendering stream.
- The Mid-Engine V8's rear quarters show jagged reflection patches where the horizon reflects off the curved paint; the model's normals are the likely cause, and this has not been checked further.
- The Sixties Convertible's steering wheel is 0.26 m across in the model, well short of the real wheel; its tail-lamp lenses are dark when unlit in shade.
- The cooked-game path (fast mesh build, saved masters, runtime textures) has been compiled but never run.

## Light, sky and rendering

Code: `Source/OSDS/{Public,Private}/Environment/`. Config: the rendering part of `Config/DefaultEngine.ini` and `Config/DefaultScalability.ini`. No assets: the sky is built in C++ at run time from engine components and Epic's engine content (`/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst`).

### World frame

The sun and moon are placed in an east-south-up frame: **+X east, +Y south, +Z up** (north is -Y), the left-handed frame Cesium for Unreal uses for a local tangent plane. Unreal yaw 0 looks east; a compass heading *h* is yaw *h* - 90. `AOsdsEnvironment::NorthYawDeg` turns the map if a world stream ever puts north elsewhere. `FOsdsSolarPosition::ToWorldDirection` / `FromWorldDirection` convert azimuth and elevation.

### Pieces

| Class | Job |
|---|---|
| `FOsdsSolarPosition` | Sun from latitude, longitude and a UTC instant with the NOAA solar-calculator algorithm (Meeus), about 0.01° (the test reproduces NREL's SPA reference case to 0.03°), with NOAA's refraction. Moon from Meeus chapter 47 (largest terms, about 0.1°) with topocentric parallax and the phase of chapter 48. `SunFractionalYear` keeps the Godot client's formula (`godot-final:game/SurveyDaylight.gd` `solar_for_day`) for comparison: its Spencer declination runs about 0.45° low in late April. |
| `FOsdsDaylightModel` | Photometry in SI units: extraterrestrial sun 1361 W/m² × 93.9 lm/W = 127.8 klx at 1 AU; IES clear / partly cloudy / overcast daylight for the horizontal illuminance; log-linear twilight (about 3.4 lx at -6°); Allen's lunar phase law (0.32 lx full moon above the air); ISO 2720 reflected-light EV100; Koschmieder visibility (2 % contrast). |
| `FOsdsWeather`, `FOsdsWeatherConditions` | Reads the object `helper/conditions.mjs` writes (`cloud`, `visibility_m`, `wet`, `station`, …; an optional raw `wx` string splits rain from snow). A METAR "10SM" cap is not taken as measured haze. Road surface water rises with a 3-minute time constant in rain and dries with 15 minutes (proposal 18). Maps sky cover to the cloud material's coverage. |
| `AOsdsEnvironment` | The sky actor: sun and moon directional lights (only one casts virtual shadow maps at a time), `SkyAtmosphere`, volumetric clouds, height fog, a sky light with real-time capture and cloud occlusion, and an unbound post-process volume for the camera. `SetPlace`, `SetUtcTime` / `FollowSystemClock` (default: the real clock), `TimeScale`, `SetWeather`, `GetRoadWetness`, `GetSunDirection`, `Describe`. |
| `UOsdsEnvironmentSubsystem` | Spawns one environment in every game world (unless the level has one), turns off any other sun, sky, cloud, fog and sky light in the level and in every streamed level or World Partition cell added later (`FWorldDelegates::LevelAddedToWorld`), applies the command line and the graphics preset, and owns the `OSDS.*` console commands. |
| `FOsdsGraphics` | The Low / Medium / High / Ultra presets and the auto-pick. |
| `FOsdsPerfSampler` | Frame, GPU (RHI timestamp queries, what `stat unit` shows), game- and render-thread times over a window; logs `OsdsPerf:` and appends `Saved/Profiling/OsdsPerf.csv`. |
| `AOsdsLightingLab` | The measurable test street and its capture / timing script (below). |

### Light in physical units

- **Sun**: 127.8 klx scaled by 1/R² (Earth-Sun distance from the ephemeris), angular diameter 0.533°, white; `SkyAtmosphere` applies the per-pixel transmittance, so low suns redden and dim by themselves. Below -1° it stops casting shadows; below -18° it is switched off.
- **Moon**: Allen's phase law × (mean distance / distance)², slightly cool (the eye's Purkinje shift; physically it is a little redder than the sun). It is the second atmosphere light (index 1), casts the shadows once the sun has set, and is off while the sun is above 10°.
- **Sky light**: real-time capture of the rendered atmosphere and clouds, lower hemisphere from the atmosphere's lit ground (`GroundAlbedo` 0.12), cloud ambient occlusion over 50 km.
- **Air since 4.4** (`FOsdsHaze`, `osds.Look.Haze 1`; 0 is what the lines below describe): where the airport only says "10 miles or more", climate and humidity set the haze. A closed deck (cover 0.9 and up, rain, snow) is an own sky dome (`OsdsOvercast`, CIE overcast luminance with noise clouds); the volumetric clouds, the sun's shadows and the sun-lit haze are off behind it, and the height fog draws the haze in the dome's horizon light. The second fog layer is ground fog or morning mist. Volumetric fog runs only for mist, and for lamps at night in rain or fog. The drawn air follows a change of weather in 45 s; what goes by the light (exposure, rooms behind glass, the mirrors) reads `DrawnCloudCover` and `GetClosedDeck`, not the report. The mirrors' own cloud sums (`osds.Mirrors.CloudMatch`) step back as the deck closes, as the deck is in their picture already.
- **Haze**: the atmosphere's Mie (aerosol) extinction comes from the visibility: 3.912 / V minus clean-air Rayleigh (0.0116 /km at 550 nm), single-scattering albedo 0.93, Ångström exponent 0.7, scale height 1.2 km, asymmetry 0.76. Unreal's default aerosol (0.0044 /km) is an 880 km visibility; ours defaults to 40 km (aerosol optical depth about 0.1) when nothing is observed. Below 8 km the rest of the extinction becomes a 150 m ground fog (`ExponentialHeightFog` density = σ[1/km] / 100, because Unreal stores density × 1000 per centimetre).
- **Clouds**: Epic's simple volumetric cloud material, layer 1.2–7.2 km (Florida fair-weather cumulus base), coverage from the sky cover. Its `Cloud_GlobalCoverage` is an offset, not a fraction: a sweep of lab captures put the knots at CLR -0.5, FEW (0.19) -0.25, SCT (0.44) -0.12, BKN (0.78) 0.0, OVC 0.35 (0.2 still let the sun through).
- **Camera**: histogram auto exposure in EV100 (`r.DefaultFeature.AutoExposure.ExtendDefaultLuminanceRange`), metering the middle 10–90 % of the histogram. The environment computes the reference EV100 (an 18 % grey horizontal card under this sky; 15.6 at a clear Miami noon, "sunny 16") and limits the camera to reference -3 … -0.5 EV with +0.7 compensation. The band comes from photographs: on sunny Ocean Drive, Commons EXIF shows cameras exposing 1.1 EV (December noon, f/1.8 1/2527 s ISO 50) and 1.6 EV (January afternoon, shaded street, f/3.6 1/800 s ISO 160) below the grey-card reading, never above it. Below reference EV 10 the camera compensates only 55 % of the loss (`DisplayEV100`), so a full-moon night shows about 6 EV darker than day rather than as daylight, and colour fades with the light (saturation down to a third by EV -2, rod vision). Local exposure 0.8 / 0.8 compresses the tropical contrast as a phone camera's HDR does; bloom 0.25, no lens flare, vignette 0.15, no chromatic aberration.
- **Renderer** (`DefaultEngine.ini`): Lumen global illumination and reflections on mesh distance fields (software Lumen; hardware ray tracing is off), virtual shadow maps, TSR, `SkyAtmosphere` affecting the height fog, no static lighting.

### Graphics presets

Each preset sets every Unreal scalability group to one level and the TSR screen percentage; `DefaultScalability.ini` adds the volumetric-cloud shadow and sky-occlusion budgets and gives Ultra a 100 % TSR history.

| Preset | Scalability | Screen % (TSR) | Lumen GI / reflections | Cloud shadow map / steps |
|---|---|---|---|---|
| Low | 0 | 50 | off / off (sky light + distance-field AO) | 192 / 12 |
| Medium | 1 | 58 | on / off | 256 / 16 |
| High | 2 | 67 | on / on | 384 / 24 |
| Ultra | 3 | 75 | on / on (Epic quality) | 384 / 32 |

Measured in the lighting lab on the owner's RTX 2070 Super with Max-Q Design (8 GB, driver 32.0.16.2114, on mains power, GPU power-capped at about 90 W and 1650 MHz), 1920 × 1080 fullscreen, i9-10885H, Development editor build in `-game`, 10–12 s windows:

| Scene | Low | Medium | High | Ultra |
|---|---|---|---|---|
| Clear noon, street view (FEW cloud) | 225 fps (GPU 3.2 ms) | 141 fps (6.1 ms) | 95–99 fps (9.7 ms) | **72 fps** (GPU 13.6 ms, frame p95 15.4 ms) |
| Broken cloud (BKN), 17:30 EDT, props view | 198 fps (4.7 ms) | 123 fps (7.7 ms) | 88 fps (11.0 ms) | **65 fps** (GPU 15.1 ms, frame p95 17.4 ms) |

Before the budgets, Ultra ran 52 fps (19.0 ms): `ProfileGPU` showed the cloud shadow map and cloud sky occlusion at 6.0 ms (Unreal's default 128-step march; the cost follows the map size, 4.6 ms at 768 texels) and TSR at 4.0 ms (a 200 % history at 3840 × 2160 for a 1080p output). The lab street is light (about 1 500 boxes, no foliage or cars), so streamed real places will cost more; these numbers are the lighting's own cost. Windows where another Unreal process shared the GPU (every pass, even tonemapping, took 3–10 times longer) were discarded; repeat any run that disagrees with its twin. A review re-run of the broken-cloud props view (1920 × 1080 windowed, final config) gave Ultra 63–65 fps (frame p95 17.5–18.6 ms) and High 90 fps.

**Auto-pick** (`FOsdsGraphics::AutoPick`, run once per process unless `-OsdsGraphics=` names a preset or `keep`; skipped without a renderer (`-nullrhi`, servers) and in Play-In-Editor, which shares the editor's own scalability, unless a preset is named): software and integrated adapters → Low; RTX 40/50, RTX 30 (3050: Medium), RX 7000/9000, RTX 2070/2080, RX 6000 → Ultra; RTX 2060 → High; Arc, GTX 16, RX 5000, Apple M → Medium; GTX 10 → Low. A laptop part (Max-Q, Laptop, Mobile) is one tier below its desktop name, so the owner's RTX 2070 Super Max-Q starts on **High**. Ultra needs 7 GB of VRAM, High 4.5 GB. Unknown adapters use Unreal's synthetic benchmark.

### Lighting lab

`-OsdsLab` builds a measurable street at the world origin from engine basic shapes: an asphalt road (albedo 0.085) running north-south with dashed lane lines and a double yellow centre line, 15 cm kerbs and concrete sidewalks (0.30), a row of pastel stucco hotels on the west side (Ocean Drive's paint chips, eyebrow ledges, dark glass), a lawn (0.045), the beach walk, sand (0.45) and sea to the east, an 18 % grey card on a stand and a horizontal one, white / 18 % / black / chrome spheres, and a car-sized box (the 1999 roadster's 3.95 × 1.68 × 1.23 m). In the editor build (`UnrealEditor.exe -game`) the surfaces are a tiny parametric material made at run time; a cooked game falls back to `BasicShapeMaterial`.

Script (all optional; see `AOsdsLightingLab::StartScriptFromCommandLine`):

```text
-OsdsLabShots=name@2025-04-24T17:19:00Z[#console cmd|cmd],...   times to capture (~ stands for a space in commands)
-OsdsLabViews=street,props,facade,sky,road                     camera poses
-OsdsLabCapturePresets=ultra                                   presets to capture with
-OsdsLabPerf=low,medium,high,ultra -OsdsLabPerfSeconds=12 -OsdsLabPerfView=street
-OsdsLabOut=<dir> -OsdsLabSettle=6 -OsdsLabQuit
```

Each capture writes `<shot>_<view>_<preset>.png` and a JSON sidecar with the sun, the reference EV and the screen position of named probe points (grey cards, sphere tops, road, facade, car side) for pixel readback. Settling waits for shader and asset compilation first.

Console commands: `OSDS.Env.Time <ISO UTC> [timescale] | now`, `OSDS.Env.Place <lat> <lon> [elev m]`, `OSDS.Env.Weather <cloud> [visibility km] [rain] [humidity %] [wind m/s] [mm an hour]`, `OSDS.Env.Report`, `OSDS.Env.Look <name> <value>` (look development: cloud material scalars, layer, aerosol, exposure, saturation), `OSDS.Graphics <auto|low|medium|high|ultra>`, `OSDS.Perf <seconds> [label]`, `OSDS.Capture <name>`. Command line: `-OsdsLat= -OsdsLon= -OsdsElevation= -OsdsUtc= -OsdsTimeScale= -OsdsConditions=<file> -OsdsCloud= -OsdsVisibilityKm= -OsdsHumidity= -OsdsWindMs= -OsdsRain [-OsdsRainMm=] -OsdsGraphics= -OsdsNoEnvironment`.

- [The lab street at Miami Beach (25.778, -80.131) on 24 April 2025: 10:35, solar noon, 17:30, 19:10 and dusk EDT, and a full-moon night on 12 May](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal-lighting/lab-times-of-day.jpg)

- [Sky cover from the weather hook at 15:00 EDT: scattered, broken, overcast with 8 km visibility, and morning mist at 2 km](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal-lighting/lab-weather.jpg)

### Against photographs of Ocean Drive

Compared at matching times of day with [Miami Beach - Hotels along Ocean Drive (2023)](https://commons.wikimedia.org/wiki/File:Miami_Beach_-_Hotels_along_Ocean_Drive_(2023).jpg) (P. Hughes, CC BY 4.0; 9 December 2023, 11:49) and [South Beach Ocean Drive Strip, January 2018 - 01](https://commons.wikimedia.org/wiki/File:South_Beach_Ocean_Drive_Strip,_Miami_Beach_Florida,_January_2018_-_01.jpg) (Infrogmation of New Orleans, CC BY 2.0; 16 January 2018, 15:39). Links only; the photographs are not in the repository.

- **Sunlit ground is close, a little bright.** Sunlit asphalt reads sRGB (136, 130, 121) in the December photograph and (146–161, 142–157, 132–149) across the road in the lab's street view at noon (two separate runs), both warm-grey: 0.3–0.5 EV brighter in linear light; sunlit concrete and sand sit where the photograph's do. In the 17:30 props view the shaded lawn reads 0.31 of the sunlit lawn (display luminance; the sidewalk 0.40, its sunlit part already in the tone curve's shoulder), near the 0.18–0.32 shadow-to-sun ratio the Godot client measured from photographs.
- **The sky is paler than the photographs.** At 25° elevation away from the sun the lab sky is (126, 155, 181), the December photograph (98, 150, 213). Raising the visibility from 40 to 200 km or the saturation by 15 % moves it only part of the way; some of the gap is the phone's rendering (saturation, sky polarisation), some may be the aerosol model. Open.
- **Afternoon shade is darker and bluer than the January photograph.** Shaded asphalt reads (53, 67, 86) in the lab against (115, 115, 119) in the photograph, shaded stucco (148, 143, 160) against (177, 187, 193). The photograph's camera exposed for the shade (1.6 EV under the grey-card reading) and its street is lit by sunlit facades the lab does not have; with average metering the lab's open sky holds the exposure down. Open: a camera white balance that follows the illuminant mix, and real streets around the lab.
- **Twilight** turns the whole scene magenta at -3° (the atmosphere's twilight sky); real dusk photographs keep a bluer zenith. Open.
- Moonlit nights are dim and almost colourless, with the moon's aureole in the haze; there are no stars yet.

### Threads and lifetime

Everything here runs on the game thread: the environment ticks in `TG_PrePhysics` and only sets component properties, which Unreal hands to the render thread itself. `GetRoadWetness()` is game-thread state; a tyre model stepping on the physics thread (Chaos async physics) must copy it into its per-step inputs on the game thread rather than read the actor. The perf sampler runs on the core ticker, which outlives worlds, so the lab reaches itself from its callback through a weak pointer.

### Light that is not the sky's

`AOsdsEnvironment::SetArtificialIlluminanceLux(lux)` adds light that is not the sky's to the reference exposure (it joins sun, sky and moon in `FOsdsDaylightModel::ReferenceEV100`). The player's car sets it while its low beams are on: two lamps of 15 000 cd seen by a grey card 30 m ahead, 33 lx, so a moonless night meters at EV100 3.9 (band 3.7..6.2) instead of -11, the way a driver's eye or a dash camera adapts to the lit road. By day it changes nothing (below 0.01 EV). A change under 5 % does not re-meter. Street lighting, when the world stream places it, belongs here too.

### Tests

`OSDS.Environment.*` (12 automation tests, headless with `-nullrhi`): `Sky.Actor` (an environment in a throwaway game world: the sun light points along the ephemeris direction at extraterrestrial lux, shadows move from sun to moon at night, the noon reference EV, a level's own sun turned off by the level-scoped takeover), `Solar.SpaReference` (NREL SPA case, zenith 50.11162°, azimuth 194.34024°, equation of time, declination), `Solar.GodotAgreement` (the taste test's Panoramax frame, the Godot formula within 0.75°, the almanac declination), `Solar.Calendar` (solstice declination, overhead sun on the tropic, equation of time in November and February, Miami solar noon, a night sun), `Solar.Refraction`, `Solar.WorldFrame`, `Moon.Meeus` (examples 47.a and 48.a, a full moon), `Daylight.Illuminance` (noon 95–125 klx and EV100 15–16, overcast, low sun, monotonic twilight, civil dusk, moonlight, the night display curve), `Daylight.Visibility`, `Weather.Conditions` (the helper's JSON, rain vs snow, the 10 SM cap, empty and invalid input), `Weather.RoadWetness` (time constants, frame-rate independence, cloud coverage knots), `Graphics.AutoPick` (tiers, laptop step-down, VRAM caps, parsing, percentiles).

### Next

Stars and a moon disc with phases; wet road materials reading `GetRoadWetness`; METAR polling through the helper at run time; a white balance that follows the light; rain and snow particles; the lab's comparisons repeated on the streamed Miami Beach tiles once the world stream draws them, at the exact Panoramax pose of the Godot taste test (4b6d216b, 2025-04-24 14:34:52 UTC, heading 7°, 70.8° horizontal field of view; the lab's `morning` shot uses that time).

## Live world and AI detail

Source: `Source/OSDS/{Public,Private}/Live/`.

The world matches the real place now. `UOsdsLiveWorldSubsystem` (a tickable world subsystem) reads free public feeds over Unreal's HTTP module for the place under the car, with no key:

| Feed | Source | Period | What it changes |
|---|---|---|---|
| weather | Open-Meteo `current` (15-minute model analysis) | 10 min | cloud cover, visibility (mist, fog), rain and snow (road wetness), wind, temperature |
| metar | aviationweather.gov METAR, nearest station within 40 km and 90 min | 10 min | overrides cloud, visibility and precipitation with what the airport observer reports |
| air | Open-Meteo air quality (CAMS) | 30 min | aerosol optical depth sets the haze in clear air: sigma0 = tau / H over the 0.7 km marine layer |
| sea | Open-Meteo marine | 30 min | waves, sea temperature, sea level with tides |
| tide | NOAA CO-OPS water level (datum MSL), nearest gauge within 30 km | 6 min | observed tide (Virginia Key for Miami Beach) |
| aircraft | adsb.lol `/v2/point`, 25 nm | 10 s | `AOsdsLiveSky` flies the real aircraft overhead |
| state | US Census geocoder | each place | picks the state's road inventory |
| roads | FHWA HPMS 2024 (`geo.dot.gov`, `HPMS_FULL_<state>_2024`), 3 x 3 km | each place, 7 days | measured daily traffic (AADT), trucks, lanes, speed limit, roughness (IRI) per road section: `TrafficAt` |
| photos | Wikimedia Commons geosearch, 600 m | each place, 7 days | freely licensed photographs of the place (CC BY, CC BY-SA, CC0, public domain) with artist and licence: `GetPhotos` |

`FOsdsLiveData` holds the parsers and rules with no network code, so each has a test on a recorded feed (`OSDS.Live.*`). `Fuse` takes the model analysis as the base and lets a near, recent airport observation win where it measures. The car moving 5 km reads the slow feeds again. Every answer except aircraft is kept under `Saved/Live` with its place and time, so a start uses the last data at once and an offline start keeps a real sky up to 6 hours old. Failures back off (15 s doubling, up to the period). Every request (feeds and photo copies) goes through one budget: at most 3 in flight, each host at most once a second (Wikimedia once every 1.5 s), at most 600 an hour in all. Rain and snow from a METAR use the same present-weather rules as the helper's conditions (`FOsdsWeather::IsRainWx`, `IsSnowWx`).

Wet roads: every 2 s the environment's road water (`GetRoadWetness`, which live rain fills over about 3 minutes and dries over 15) goes to the asphalt material's `Wet` scalar. Water fills the pores and darkens the stone (about 0.6 of the dry albedo, Lekner and Dorf 1988), the surface turns glossy (roughness 0.35), and above 0.4 water stands in the low spots of the macro texture (roughness 0.04, flat normal), where the lamps and lights reflect. `OSDS.Live.Wet <0..1>` and `-OsdsLiveWet=` force it for look tests.

The sea: in the same pass the sea material gets `SeaLevelCm` (the observed tide at the nearest NOAA gauge within 30 km, else Open-Meteo's sea level with tides, both above mean sea level), which a world position offset adds to the open sea only (vertices within 8 cm of the -10 cm mean-sea-level surface the tile builder makes, so lakes and pools stay), `WaveScale` (measured wave height / 0.3 m, 0.3 to 5) on the swell's six wave trains, and `WaveDir`, the direction the swell travels (from + 180 degrees).

Wind in the palms: the palms' meshes draw their fronds with the foliage layer material, so the live world makes one instance of it with `WindMs` (the 10 m wind) and `WindDir` (downwind, from + 180 degrees) and puts it on every static mesh slot that draws the layer material. The material's world position offset bends each frond along the wind by 1.1 cm per (m/s)^2 at the tip (capped at 1.6 m; along the frond as s^2), dips it by a quarter of that, modulates it with two slow sines (gusts) and adds a faster flutter; the phase comes from the palm's world position. `-OsdsLiveWind=<m/s>` forces the wind for look tests, with live weather on too: `AOsdsEnvironment::SetWeather` puts it in the weather, so trees, grass, palms, water, mist, clouds and rain have the same one. The wind on the car belongs to the vehicle model. A chosen sky on the command line (`-OsdsConditions`, `-OsdsCloud`, `-OsdsVisibilityKm`, `-OsdsRain`, `-OsdsHumidity`, `-OsdsWindMs`) wins; `-OsdsNoLive` turns the feeds off; unattended runs (tests, captures) are offline unless `-OsdsLive`. Console: `OSDS.Live.Report`, `OSDS.Live.Refresh`. When the first weather arrives the HUD shows one line ("Live now: 27 C, partly cloudy, ...").

Traffic patterns: `TrafficAt(world position)` takes the counted road section within 40 m and scales its daily count to now: the day-of-week factor (Sunday 0.82 to Friday 1.10), the share of the day in the local hour (typical urban weekday and weekend curves after the FHWA Traffic Monitoring Guide, blended across the hour), and live weather (rain -5 %, snow -15 %). Local time is the sky clock plus the place's UTC offset from Open-Meteo. Vehicles per km per lane = flow / (lanes x speed limit). On Ocean Drive (13 400 a day, 2 lanes, 30 mph) that is about 1 000 vehicles an hour and 10 per km per lane at 5 pm on a weekday, under 100 an hour at 3 am. Local streets are not counted (no answer there); outside the US there is no inventory.

Aircraft: each report is placed through the drive's map frame from latitude, longitude and GNSS height (barometric when there is none), flies on by dead reckoning (great-circle step along its track at its ground speed and vertical rate, up to 30 s), and a new report is blended in over about 2 s instead of a jump. Far aircraft are lowered by the Earth's curvature with standard refraction (27 m at 20 km). The body (fuselage, wings, tail; size from the ADS-B emitter category) is basic shapes in the car paint master; the lights are emissive spheres in candela over projected area: wing tips 40 cd red and green, tail 20 cd, a red beacon at 1 Hz (400 cd), double-flash white strobes, and landing lights (250 000 cd, seen from ahead) below 3 km. A light never draws smaller than about two pixels and keeps its intensity (luminance times area), so a strobe 30 km away shows as the point it is. Aircraft on the ground are not drawn.

### AI detail engine (`FOsdsNeuralDetail`)

Without the model file (packages that leave it out) or an NNE runtime, `EnhanceAerial` applies a classic luminance unsharp mask in place instead (`UnsharpMask`: Gaussian sigma 1 px, amount 0.6, differences under 3 levels left as JPEG noise; about 15 ms for 1024 px on the worker).

A local neural super-resolution network through Unreal's Neural Network Engine: the `NNERuntimeORT` plugin (ONNX Runtime). While nobody drives (the main menu, a place still loading) it runs on the GPU through DirectML (`NNERuntimeORTDml`, 0.9 s a photograph on an RTX 2070); while driving on the CPU (`NNERuntimeORTCpu`, 26 s), so the frame keeps the whole GPU. `-OsdsNeuralDevice=cpu` or `gpu` holds it to one; held to the GPU it rests between windows while driving, to take about 35 %. The model is Real-ESRGAN General x4v3 (BSD 3-Clause; the ONNX export of Qualcomm AI Hub, with its external weights embedded by `scripts/ai/embed_onnx_external.py` into `data/ai/real-esrgan-general-x4v3.onnx`, 5 MB). It takes 1x3x128x128 and gives 4x. The streamer's worker thread hands each aerial photograph (1024 px for 2.2 km) to `EnhanceAerial` after decoding it. A cached result is used at once; otherwise the tile is drawn with the original photograph and the photograph goes to a background worker (newest first), whose result replaces the texture on every ground material that uses it. The network runs over 128 px windows with an 8 px overlap (100 windows), the 4x result is box-filtered to 2x (2048 px, about 1 m a pixel; `-OsdsNeuralScale=4` keeps 4096), and the result is saved as JPEG under `Saved/NeuralDetail`, keyed by the source file's size and time. A place costs its inference once; driving costs nothing. Measured on the RTX 2070 Super Max-Q (12 November 2026, drawing 70-88 W, not the 28 W cap): 1.4 s a photograph (about 14 ms a window) with the GPU otherwise idle, 2.9-5.0 s while the game renders at Ultra; the streamer waits for it, so a new place's first tiles appear a few seconds later. `-OsdsNoNeural` turns it off. `OSDS.Neural.Bench [image]` times one photograph without the cache.

### Scene parser (`FOsdsSceneParser`)

A semantic segmentation network on the CPU (NNERuntimeORTCpu, the three ORT threads of `DefaultEngine.ini`): the semantic head of Detectron2's Panoptic FPN R50 (Apache 2.0, COCO panoptic; Qualcomm AI Hub's ONNX export of its first stage: backbone, FPN, proposals and 54 semantic classes), fetched by `scripts/ai/fetch_open_models.py` into `Saved/AI/detectron2-panoptic-semseg-coco.onnx` (120 MB, external weights embedded by `scripts/ai/embed_onnx_external.py`). Input 1x3x800x800 in 0..1; a photograph is letterboxed at the top left and the rest is mid grey; the 54 class scores (class 0 every "thing", then the 53 COCO stuff classes) come back at a quarter of the input, and the argmax is mapped to the game's 19 scene classes (building, house, roof -> building; the wall classes -> wall; windows, doors and furniture -> fence, so never wall; tree -> vegetation; pavement -> sidewalk; things -> car). Every model output gets a buffer; the one with the class scores is used. 1.5-2.7 s a photograph. `-OsdsSceneParser=ddrnet` loads a Cityscapes DDRNet23-Slim from `data/ai/` instead (removed from the repository: non-commercial terms). `Parse` refuses the game thread and runs one job at a time (a second caller gets false at once); `ParseWithTimeout` (for commandlets) runs it on a worker and waits at most 90 s, then turns the parser off for the process. The instance is on the heap and never destroyed (an ORT environment torn down at exit hangs on its threads).

Use: `OsdsPlacePhotos::WallColourMasked` keeps the sampled pixels labelled building or wall whose four neighbouring grid cells are also wall (the parser's edge against sky and trees stays out), drops deep shadow and strongly blue pixels (B - R > 40 and B - G > 15: sky taken for wall, tinted glass; pastel blue stucco stays), needs walls on 8 % of the frame, drops clipped pixels (any channel at 250 or more), and takes the dominant coarse colour bin's median, as the colour rule does. A photograph's sRGB is the camera's exposure and white balance, not an albedo. With `-AlbedoFromPavement` (experimental, off) and at least 100 sampled pixels of sidewalk (else road), the lit quarter of the pavement is taken as concrete 0.30 (asphalt 0.12): the wall is darkened by that gain (0.5-1, never brightened) and white-balanced within 10 % on a near-neutral pavement. Tried on the start tiles it made 43 of 54 walls darker but also turned known white walls (the Breakwater) grey, because sidewalk brightness varies (new and old concrete, curbs, shade), so the committed colours are the camera's sRGB; the albedo cap and wear belong to the building material. The weights are a development tool (Cityscapes terms): `scripts/package.ps1` leaves the model out of builds, and the game runs without it. The place-facts commandlet uses it when the parser is ready and the colour rule otherwise.

## Driving shell

`Source/OSDS/{Public,Private}/Gameplay/` — the drivable loop around whatever simulates the car: input, steering and pedal shaping, cameras, HUD and pad rumble. It never applies a force; the vehicle model and every calibration band belong to the vehicle code.

| Class | Role | Ports |
|---|---|---|
| `IOsdsVehicleControl` (`OsdsVehicleControl.h`) | The seam to the vehicle: 7 calls, SI units, body frame | Powertrain's public state |
| `UOsdsInputConfig` | Enhanced Input actions and mapping context built in code | `Drive.gd` input map, `docs/controls.md` |
| `FOsdsDriverShaper` (`OsdsDriverShaping.h`) | Thumb, hand and foot: rack angle and pedal positions | `Powertrain.gd` steering map, plan 04 |
| `AOsdsPlayerController` | Reads actions, shapes, commands the vehicle, rumbles the pad | `Drive.gd` `_physics_process`, `_unhandled_input` |
| `AOsdsPlayerCameraManager`, `FOsdsHeadModel`, `FOsdsChaseFrame` | Driver, chase and scenic views | `Cockpit.gd` `head_view`, `ViewLens.gd`, `Drive.gd` cameras, plan 15 |
| `AOsdsHUD` | Canvas HUD, Off / Glance / Full | `Hud.gd` |
| `FOsdsHapticsModel` (`OsdsHaptics.h`) | Rumble from tyre slip, ABS and road texture | `feel/slip-haptics-audio:game/Haptics.gd` |
| `AOsdsGameMode` | Starts the drive on the real place, places the vehicle pawn (from config) on the start road once its tiles are built, streams around it and moves it with the floating origin (see "The drive") | `Drive.tscn`, `Drive.gd` start |
| `AOsdsDriveCapture` | `-OsdsDriveCapture`: cockpit, chase and top-down shots of the real drive | `checks/Screenshots.gd` |
| `AOsdsPlaceholderVehicle` | Fallback single-track car when no vehicle pawn class is configured | none (not a OSDS model) |

### The vehicle seam

A vehicle pawn implements `IOsdsVehicleControl` and is named in `Config/DefaultGame.ini`:

```ini
[/Script/OSDS.OsdsGameMode]
VehiclePawnClass=/Script/OSDS.OsdsVehicle
```

The project config names the real Chaos car, `AOsdsVehicle`; without the setting the game mode spawns `AOsdsPlaceholderVehicle`. The shell's structs are `FOsdsDriveTelemetry` and `FOsdsDriveWheelTelemetry` (renamed from `FOsdsVehicleTelemetry`/`FOsdsWheelTelemetry` at integration, where they collided with the vehicle's reflected telemetry structs of the same names). Conventions: Unreal body axes (+X forward, +Y right, +Z up), SI units, yaw rate positive turning right, rack angle = mean front road-wheel angle in radians, positive right; wheels 0 FL, 1 FR, 2 RL, 3 RR (Godot `MOUNTS` order); the driver's eye in pawn-local centimetres (`OsdsGodotToLocalCm` converts a car file's `driver_eye`).

- `GetVehicleSetup()` — wheelbase, CG-to-front-axle, parking rack lock, assist lateral g, limit slip surplus, driver eye and sight, idle/upshift/redline rpm, gear count, published skidpad g and the braking g of the 70-0 mph distance.
- `GetVehicleTelemetry()` — body velocity and angular velocity, rpm, gear, manual/stalled/electric/service-brake flags, the rack angle applied, engine load, road roughness, and per wheel: contact, driven, ABS acting, load, slip ratio and its peak, relaxed slip angle and its 98 %-plateau angle (`OsdsHaptics::PlateauSlipAngleRad`), suspension travel, surface grip. Data a vehicle does not report keeps its default and simply produces no cue.
- `ApplyDriverCommand()` once per frame before physics (the controller is a tick prerequisite of the pawn while it possesses it): throttle, brake, clutch, parking brake, full service brake (Space), rack angle. In automatic, the vehicle keeps Godot's "brake, then reverse once stopped" pedal semantics.
- Threading: every call is made on the game thread. A vehicle that steps on the physics thread (Chaos async physics or substep callbacks) hands the command over itself, for example as async input, and answers `GetVehicleTelemetry()` from its last published game-thread copy, never by reading physics-thread state in place. Telemetry is read before the pawn ticks, so the shell shapes on state one frame old.
- `RequestGearChange(±1)`, `SetManualTransmission()`, `RequestEngineStart()`, `ResetVehicle(transform)`.

### Input

`UOsdsInputConfig::Bindings()` is the single table behind the mapping context, the `OSDS.Gameplay.Input.*` tests and this list. Analog channels are separate actions from their keys because they are shaped differently.

| Action | Keyboard | Xbox | Value |
|---|---|---|---|
| ThrottlePad / ThrottleKey | W, ↑ | RT (0.04 dead zone) | trigger linear; key ramps 3/s up, 8/s down |
| BrakePad / BrakeKey | S, ↓ | LT (0.04) | trigger linear; key ramps 2.5/s up, 8/s down |
| SteerPad / SteerKey | A/D, ←/→ (A and D cancel) | left stick X (0.12, rescaled) | see steering |
| FullBrake | Space | — | held |
| ParkingBrake | H | A | held |
| Clutch | Shift | LB | 14/s in, 2.8/s out |
| ToggleTransmission | T | B | |
| ShiftUp / ShiftDown | E / Q | RB / X | |
| StartEngine | I | right-stick click | |
| CycleCamera | C | Y | driver → scenic → chase |
| CycleHud | F2 | left-stick click | Off → Glance → Full |
| ToggleStats | F3 | — | `stat fps`, `stat unit` |
| TogglePhysics | P | — (Settings > Physics view) | `osds.Hud.Physics`: tyre loads, grip and limits, air forces, drawn over the car |
| CycleLens | F6 | — | natural 45° → true to screen → wide 67° |
| ToggleSound / ToggleLights | M / L | — | flags until audio and lamps are ported |
| CycleWipers | B | — (Your car > Wipers) | automatic → off → low → high (`osds.Car.Wipers`) |
| ToggleAtlas / FindPlace | Tab / `/` | Menu | message until the atlas and search are ported |
| Recover | R | View | upright at rest in the right-hand lane of the nearest public road within 250 m, facing its travel; else on the ground below |

`Config/DefaultInput.ini` sets the legacy `Gamepad_LeftX` dead zone to 0 so Enhanced Input's 0.12 is the only one.

### Steering and pedals: shaping that never fakes physics

`FOsdsDriverShaper` decides which rack angle a thumb or a key asks for and how fast a hand can move the wheel; the car then does what its tyres do. It ports `Powertrain.gd` with the audited corrections of `docs/research/plan-2026-11-10/04-pad-steering-pedals.md`:

- **Range** (`AvailableSteeringRad`): the Ackermann angle for the assist lateral g plus the limit slip surplus, smooth-min blended into the parking lock (roadster: 8.02° at 20 m/s, 36.6° parked).
- **Countersteer allowance**: toward the front axle's velocity angle β_f = atan2(v_y + r·a, v_x) the range opens to |β_f| + surplus (never past the lock) and a hand may move the rack that way at up to 40°/s. Keyed on β_f alone (no yaw-rate state machine); zero below 5 m/s and in reverse. A 15° slide at 45 mph can be met with 20° of opposite lock; steering into the slide keeps the normal cap. Plan 04's gate (keep it only if a slide that spins with the capped rack is caught with it) has **not** been met: on the placeholder car a gentle catch never needs the allowance, a snap to full opposite lock uses it and overcorrects into a spin that the capped rack avoids, and a 0.3 s parking-brake flick at 60 mph spins either way (`OSDS.Gameplay.Loop.PlaceholderConventionsAndSlideCatch` and the capture's slide trace). The allowance is closer to a real wheel, which has no speed cap, so it stays; the gate has to be run on the real vehicle.
- **Rack state in radians**, slewed in rad/s. When the allowance closes the rack unwinds at the return rate; it never jumps.
- **Stick map** (`ThumbstickCommand`): the stick's centre goes to lane corrections, the ends reach the full range; pad rates 2.75 and 4.4 ranges/s. Releasing returns to exactly zero (no self-centring aid).
- **Keys**: a hand's rate, 2.75 locks/s parked easing to 12°/s at highway speed (a half-second tap at 60 mph gives 6°); release unwinds first at 1.6× (at least 24°/s).
- **Pedals**: triggers linear past their dead zone; keys ramp like a foot (a 0.3 s brake tap reaches 0.75, so a no-ABS car is not locked by a tap).

### Cameras

`AOsdsPlayerCameraManager::UpdateViewTarget` builds the view from the pawn and its telemetry:

- **Driver** (default): `FOsdsHeadModel`, a port of `Cockpit.gd head_view`. A critically damped 9 rad/s spring moves the eye against the felt specific force (differentiated over the real frame time, so the lean is the same at 30 and 360 fps) (3 cm/g lateral, 2 cm/g longitudinal, clamped), braking dips the gaze 1.5°/g, the gaze leads up to 4° into a corner from 14 m/s (normalised by the car's own range, not the roadster's 0.10 rad), suspension travel rate adds millimetre vibration, and the horizon keeps 70 % of the body roll. `osds.Camera.HeadMotion` (0..1) scales all but the horizon. The lens is a vertical field of view converted to Unreal's horizontal one for the window's aspect: natural 45° (72.7° across 16:9), true to screen (`osds.Lens.ScreenHeightCm`, `ViewDistanceCm`), wide 67°.
- **Chase**: Drive.gd's offsets (5.8 m back, 1.94 m up, 1.92 m right easing to 0.35 m) in a yaw-only heading frame swung toward the direction of travel by 0.4 β (β = atan2(v_y, |v_x|), clamped ±35°, faded in from 2 to 8 m/s, no swing in reverse, held in a spin, 0.3 s lag), so a slide reads on screen. The position lag acts on the offset from the car, so the camera no longer trails further behind as speed rises. 50° vertical. A ground trace keeps it 55 cm up (probing from only 2.5 m above the camera, the rule of Drive.gd `surface()`, so an overpass deck never lifts the camera onto it) and a wall trace pulls it in front of buildings.
- **Scenic**: 7.2 m back, 4.9 m right, 3.45 m up, same frame and lag.

- [Chase view cornering at 59 mph on the placeholder car: 1.7° of rack, 4.6° of body slip, the camera swung 1.8° with the travel](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/shell-chase-cornering.jpg)

- [Chase view in a parking-brake slide at 46 mph, 34° of body slip with 11° of opposite lock: the camera has swung 7.8° with the direction of travel, so the car is seen at its slip angle](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/shell-chase-sliding.jpg)

### HUD

`AOsdsHUD` draws on the canvas in code (engine Roboto duplicated per typeface, so no UMG asset). **Glance** (default): a translucent tag bottom left with speed, gear, rpm and shift bar, and a g-g meter whose ellipse is the car's published skidpad g sideways and its 70-0 mph braking g fore and aft, with a two-second trace; it fades to 40 % while cruising and wakes on a 3 mph change or a message. **Full**: an opaque strip with the same plus the car, gearbox, view and controller-aware hints. **Off**: prompts only. Messages show at every level.

- [Driver view under acceleration with the Glance HUD](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/shell-driver-accelerating.jpg)

### Rumble

`FOsdsHapticsModel` ports the slip-haptics branch: normalised slip s = √((κ/κ*)² + (α/α*)²) per tyre, felt from s 0.75 (65 % at the plateau end 1.15, full at 2.5). The high-frequency (right) motor carries front-tyre scrub, road texture, loose surface and a faint engine buzz; the low-frequency (left) motor carries the rear tyres and driven-wheel slip, an 8 Hz ABS pulse and kerbs. New for Unreal: the impulse triggers carry the pedal's own story, right trigger = driven-wheel spin under throttle, left = a locking wheel or the ABS pulse. Unreal's channels reach the pad differently per backend, so `OsdsHaptics::ToChannels` maps them: XInput (the default plugin) drives the left motor from max(LeftLarge, RightLarge) and the right from max(LeftSmall, RightSmall) and has no trigger motors; GameInput maps LeftLarge, RightLarge to the body motors and the Small channels to the triggers. The controller plays each channel as a dynamic force-feedback effect and stops them when paused, unpossessed or ended. `osds.Rumble.Strength` (0..1) scales it. Coasting straight on a smooth road it is silent. Slip angles fade in as felt scrub between 0.5 and 2 m/s (a tyre scrubs at about v·sin α), so a car stopped sideways after a slide is quiet; wheelspin from standstill is still felt.

### Placeholder vehicle

`AOsdsPlaceholderVehicle` exists only so the shell can be driven before the vehicle pawn lands. Spawning, reset and recover probe for the ground from 3 m above the car first (a reset under an overpass stays on the road below) and only then from high above. It is a planar single-track model (relaxed slip angles, the car file's lateral law and friction, a friction ellipse, static load transfer, the engine curve, gearbox, brakes, engine braking) riding the ground on four line traces, drawn with engine basic shapes, using `nb1999`. It is never used for calibration and makes no claim about the real car.

### Checks

- `OSDS.Gameplay.*` automation tests (13): bindings against `docs/controls.md`, dead zones and directions, the Godot range numbers, exact centring, key rate at 60 mph, countersteer allowance and its slewed closing, pedal ramps, rumble (plateau angle 10.6° on the roadster, monotonic feel, silence when coasting and when stopped, which motor for understeer, wheelspin and ABS, both backends), head model offsets, brake dip and 70 % horizon, the same lean and g-meter reading from 30 to 360 fps, chase swing = 0.4 β, HUD levels, and the closed loop of shaper and placeholder car (stick right yaws right; the allowance opens past the cap in a slide; four catch variants logged).
- `-OsdsShellSelfTest` (or the `OsdsShellSelfTest 1` console command) drives the real Enhanced Input stack in the game like Godot's `checks/PadSteer.gd` and prints `OSDS SHELL SELF-TEST PASSED|FAILED`; with quit it exits 0 on a pass and 1 on a failure.
- `-OsdsShellCapture` drives a scripted lap (accelerate, corner, a 0.3 s parking-brake flick at 60 mph answered by aiming the wheels along the front axle's travel, brake) and saves six screenshots to `Saved/Screenshots/`, with a 10 Hz trace of the slide in the log. On the placeholder the flick spins the car, so the last two shots show it stopping after the spin.

### Not yet verified

Rumble and trigger levels have not been felt on a physical Xbox pad; the captures prove the levels the model asks for, not how they feel. Since integration round 1 the shell drives the real vehicle on the streamed Ocean Drive (see "The drive"); its documentation pictures above are still from the placeholder on the OpenWorld template. The countersteer allowance has not passed plan 04's slide-catch gate (see above). The self-test's failure exit code follows the engine source (a forced exit with the code) and has not been triggered.

## The drive (integration)

Source: `Gameplay/OsdsGameMode`, `Vehicle/OsdsVehicle` (the seams), `Gameplay/OsdsDriveCapture`; tests in `Private/Tests/DriveIntegrationTests.cpp`. Integration round 1 (branch `unreal/round1`) joined the five streams: vehicle core, world, car presentation, lighting and the driving shell.

### What a launch does

`UnrealEditor.exe OSDS.uproject -game` (no map argument) loads `/Engine/Maps/Entry`, an empty engine map, and `AOsdsGameMode`:

1. `InitGame` decides that this is a drive on the real place (any game world, unless `-OsdsNoWorld` or the lighting lab's `-OsdsLab`). It has to be decided there: the local player logs in (`PostLogin` → `RestartPlayer`) while the map loads, before `StartPlay`, and is held from then on.
2. `StartPlay` starts the world stream at the bundled Miami Beach start (25.78000, -80.13025; no network, no helper process) and puts the sun and moon at that latitude and longitude, at the real UTC time unless `-OsdsUtc=` pins it.
3. Each frame the held player sees "Building Ocean Drive, Miami Beach · n of 9 tiles". When `AreTilesReadyAround(start, 1)` is true (all nine tiles built and their collision traced, 13–16 s on the i9-10885H), the car is spawned in the right-hand lane of `StartRoad` (`FindRoadPose`, the lane centre the markings use) facing its direction of travel, 3 cm up, and settles on its springs. After `StartTimeoutSeconds` (180 s) it is placed on whatever is there.
4. From then on the game mode hands the car's position and velocity to the streamer every frame (`SetFocus`) and moves the car with the floating origin (`OnRebased`: a physics teleport that keeps the velocity, and a camera snap).

| Setting (`Config/DefaultGame.ini`, `[/Script/OSDS.OsdsGameMode]`) | Default | Command line |
|---|---|---|
| `VehiclePawnClass` | `/Script/OSDS.OsdsVehicle` (the Chaos car); unset gives the shell's placeholder | — |
| `StartCarId` | `nb2001_lowered` (a remembered car is used only if Drivable; the picker holds Drivable cars in `picker_order`) | `-OsdsCar=mustang65` (any Car file) |
| `StartRoad` | `Ocean Drive` | `-OsdsStartRoad=<name>` |
| — | bundled Miami Beach | `-OsdsStart=lat,lon` (nearest public road; needs the atlas helper) |
| — | real clock | `-OsdsUtc=2026-11-11T16:00:00Z` |
| — | auto-picked preset | `-OsdsGraphics=low`, `medium`, `high` or `ultra` |

### The seams

- **Shell → vehicle.** `AOsdsVehicle` implements `IOsdsVehicleControl`. `ApplyDriverCommand` passes the shaped pedals, clutch, parking brake and full service brake to the movement component in one locked write (`SetDriverControls`), with `bDirectRack`: the shell's shaper has already applied the steering rates, the speed cap and the countersteer allowance, so the physics step applies `RackAngleRad` as given and only stops it at the car's parking lock (the vehicle's own thumbstick shaping is bypassed, not doubled). `GetVehicleTelemetry` maps the vehicle's published copy of the last physics step (`ToDriveTelemetry`): body-frame velocity and yaw rate (new telemetry fields), rpm, gear, rack angle in radians, per-wheel contact, load, slip ratio, slip angle in radians, ABS (release under 0.95), driven wheels from the car file, suspension compression from full droop, and the tyre's 98 % plateau angle for the rumble. Gear refusals ("Hold the clutch to change gear") reach the driver's screen from the pawn's tick. `GetVehicleSetup` derives the shell's numbers from the car file (CG to front axle from the front weight share; braking g from the 70–0 mph distance; the driver's eye moved from the Godot origin to the body centre). The shell's structs were renamed `FOsdsDriveTelemetry` / `FOsdsDriveWheelTelemetry`: their old names collided with the vehicle's reflected telemetry structs.
- **Vehicle → car model.** `AttachCarModel()` builds the downloaded model on the pawn (blocking the first time; the roadster's Nanite body then comes from the DDC) and attaches it `CollisionShapeCenterYM` below the body centre, where the Godot car origin is. Every part has collision off, so nothing welds into the Chaos body. The pawn is the model's `IOsdsWheelStateProvider` (`ToVisualState`): the model's steer is positive left where the vehicle's is positive right; camber from the wheel's inclination with the side's sign; spin wrapped to one turn; bump = static strut length minus the current one. Brake lamps follow the service brake. Head and tail lamps follow the sun (on from 1° below the horizon) or the L key.
- **Low beams.** Two spot lights leave from just ahead of the head-lamp lenses (`GetHeadLampLocations`): 15 000 cd peak each (a late-1990s halogen H4 reflector), aimed 1.5° down, a bright core of 8° and an edge of 32° half angle, 3200 K, shadowed, out to the 1 lx distance (122 m). While they are lit the player's car tells the environment about its light (`SetArtificialIlluminanceLux`, see "Light that is not the sky's"), so the camera adapts to the lit road instead of staying open for starlight.
- **World → vehicle.** The car is placed only when the tiles under it have collision (`IsCollisionReady`), on `FindRoadPose`'s lane. Recover (R / View) uses `FindRoadPose` with no name: the nearest public road's right-hand lane within 250 m (service ways excluded), facing its travel, else upright on the ground below.
- **Environment and other worlds.** The turntable destroys the real-sky environment (it has its own studio sun); the world preview adds its own sun only with `-OsdsNoEnvironment`.
- **Rendering settings found at integration** (`Config/DefaultEngine.ini`, `[SystemSettings]`): `r.EyeAdaptation.CachedLightingPreExposure=7.5`, because the real sun meters EV100 13.6–15 and clipped Lumen's cached lighting and the sky capture with the engine's default of 4 (safe to EV 12; an on-screen warning said so); 7.5 covers EV -4.5 to 15.5. `r.Shadow.Virtual.AllowScreenOverflowMessages=0` hides the virtual shadow map's "non-Nanite marking job queue overflow" banner, which the large runtime tile meshes raise on wide views; the cost behind it is still there.
- **Build.** Unity builds are off for the module: each stream keeps file-local helpers (`Tau`, `Smooth01`, test flags) in anonymous namespaces that collide when files are pasted together.

### Captures

`-OsdsDriveCapture` (`AOsdsDriveCapture`): once the car is on the road, the tiles around it are ready and no shaders are compiling, it waits 8 s for the springs, exposure, TSR, Lumen and the shadow pages to settle, then saves `drive-cockpit`, `drive-chase` and `drive-top` (straight down from 35 m, nose up) of the parked car, drives off at 45 % throttle through the real input stack (the right-trigger axis), saves `drive-cockpit-moving` and `drive-chase-moving` with the HUD at a glance, brakes to a stop and quits. Output: `Saved/Screenshots/OSDS/Drive/` (`-OsdsDriveCaptureOut=DIR`); one `SHOT` log line per picture with speed, gear, rpm, wheels on the ground and the sky. `-OsdsKeepOpen` leaves the game running.

- [Ocean Drive from the driver's seat of the 1999 roadster, 11:00 EST](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/drive-cockpit.jpg)
- [The roadster at 30 mph on Ocean Drive, chase camera](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/drive-chase-moving.jpg)
- [Straight down on Ocean Drive: the car in the right-hand lane of the southbound carriageway](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/drive-top.jpg)
- [Ocean Drive before dawn under the low beams](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/drive-night-chase.jpg)

### Tests (`OSDS.Drive.*`)

| Test | What it checks |
|---|---|
| `Mapping` | Vehicle telemetry to shell telemetry and to the model pose: signs (a right turn is negative model steer, lean to the right is negative camber on the left wheel), spin wrapped, bump, brake lamps, gear, radians, ABS per wheel, driven wheels, travel from droop, plateau angle |
| `ShellControl` | The real car through `IOsdsVehicleControl` with threaded physics: eye inside the cabin on the left, four tyres down, throttle drives it (16.4 m/s after 4 s), the rack takes the shaped angle exactly and yaws right, the rack stops at the lock, brake lamps, recover pose and height |
| `OceanDrive` | The bundled start ring streams with collision (9.5–13 s), Ocean Drive is found, the car rests on the streamed road at ride height (body centre 49.0 cm over the road against 46.0 static) and drives 16 m along the lane in 5 s at 40 % throttle with 0.05 m of drift and four wheels down |
| `LowBeams` | Night EV100 -11.1 rises to 3.9 with the lamps, noon unchanged; two beams ahead of the front hubs, one each side, aimed forward and 1.5° down, in candela; off by day, on with the switch, on at night by the sun |

The shell's `-OsdsShellSelfTest` now runs on the real car on Ocean Drive (it waits for the car to be placed) and passes.

### What it looks like (11 November 2026, Ultra, 1600 × 900)

Compared with photographs of Ocean Drive (South Beach, the Lummus Park side) and of 1999 roadsters. Most unreal first:

1. **The buildings are boxes.** Ocean Drive is a row of 1930s Art Deco hotels: pastel stucco, eyebrow ledges, vertical fins, porches with tables and umbrellas, neon names. Here they are flat extruded footprints in a generic paint and brick palette with black square windows, no roof detail and no ground floors. This alone makes the place unrecognisable.
2. **No palms, no people, no parked cars, no traffic.** Lummus Park's coconut palms line the whole east side, the west kerb is parked solid and the sidewalks are full. The street is empty and treeless.
3. **The park and beach are a blurred aerial photograph.** The 2 m/px image is draped flat: grey-green smears with no grass, sand, low walls or paths, and its tone changes at photo boundaries.
4. **Haze and sky.** The late-morning sky is milky white towards the horizon and the scene is washed out; Miami in November photographs as a deep blue sky with cumulus and hard, high-contrast light. Buildings 500 m away already fade into haze.
5. **Night is too empty.** Under the low beams the road and the facades they reach are lit, but there are no street lights, lit windows or neon, so Ocean Drive at night (one of the brightest streets in Florida) is a black void around one beam. The beam is a round cone with no low-beam cut-off, so it lights facades above the horizon, and it has no structure.
6. **Road surface.** The asphalt is too pale and its aggregate too coarse and contrasty (terrazzo-like white specks); real Ocean Drive asphalt is darker, patched, with tyre polish in the wheel paths. Only a dashed centre line: no edge lines, parking bays or crosswalks. The sidewalks are near-white with pink blotches from the aerial.
7. **The cockpit.** The roadster interior has the right shapes, but its plastics read as one flat blue-grey (shade lit by a blue sky, no white balance); the mirrors were flat pale blue (they now reflect the road, see Mirrors); the radio always reads 2:15.
8. **The car itself is closest to real.** Paint, wheels, glass, soft top and shadow read well in the turntable and chase views. Against a 1999 NB1: the model is an NB2 facelift (projector head lamps, different bumper) with a Nardi wheel; the lit lamps are flat glowing shapes; the tyres have no sidewall lettering; there are no number plates.
9. **Motion.** At 45 % throttle the automatic holds first gear to 6250 rpm at 30 mph (the ported Godot gearbox changes up at 6700 rpm whatever the throttle; a driver or a real automatic changes up near 3000 rpm at part throttle), so a gentle pull-away screams.

### Round 2: world detail (11 November 2026)

Items 1-6 and 9 of the list above were worked on; the captures are [`docs/images/unreal/round2-*`](https://github.com/simcruisegame/osds/tree/v4.3.0/docs/images/unreal) (before: `round2-before-*`). Compared again with Panoramax 4b6d216b (Lummus Park and the Ocean Drive frontage, CC BY-SA 4.0).

- **Buildings** (`World/OsdsTileDetail`, `BuildBuildings`). Footprints in the Miami Beach Architectural District (`StyleForPlace`: about 25.763-25.800 N, 80.146-80.125 W) get an Art Deco recipe up to 26 m: the restored pastel stucco palette with white or contrasting trim, a 0.9 m parapet, three speed-line bands under it on the street front, cantilevered eyebrows over every upper storey (on the front, and all round on half the hotels), a raised porch 2.2 m deep under the upper floors with columns, terrazzo floor and a glazed back wall (when both corners are convex and the building is deep enough), canvas awnings over the other shopfronts, a stepped tower over the entrance of the longest street front with neon up its edges, and neon along the parapet on half of them. Taller footprints in the district are white condominium towers with a balcony slab and glass rail every storey. A facade is "front" when a public (non-service) carriageway lies within 11 m of it. Elsewhere the generic palette stays. All of it is light geometry (a facade is a handful of quads); the material draws the rest from the surface kind in UV1 (`OsdsSurfaceKind`) and (metres along, metres up) in UV0: windows on a 3.1 m storey grid with frames, mullions, reveal shadow and blinds; shopfront glass in the street front's ground storey; stucco grain, rain streaks and splash grime; roof membrane; neon tubes; lamp lenses; palm bark rings.
- **Wall mix** (`OsdsWallMix`, `osds.World.WallMix` 1 / 0). What a wall is built of is drawn from the surveys' shares for its state, age, use and height; its paint from a palette for the material (estimate), kept apart from the walls next to it. What is known of the building always wins: the color of a photograph or place record, then the one mapped in OSM, also on deco hotels and towers (whose mapped material does not change their stucco form). Roof colors come from the sharp NAIP photograph if it is here when the tile is built (`osds.World.RoofPhoto` 1 / 0), away from edges, leaves, shade and glare; the build never waits for it. A roof only shifts the odds for the wall.
- **Facade grammar** (`OsdsFacade`, `osds.World.FacadeGrammar` 1 / 0). Big walls on every side get a base, floors and bays, and a cap, as thin strips (at most 150 quads a wall); the panes stay in the shader (ADR 0006). Why not Unreal's PCG plugin: in 5.8 it does run in a packaged game and its grammar steps can run off the game thread, but graphs are started by a game-thread tick with a 5 ms budget, each needs an actor or component as its source, and its mesh spawner runs on the main thread and leaves instanced components. Our tiles are built whole on a worker into one mesh.
- **Walls with depth (4.4)** (`OsdsWallDepth`, `osds.World.WallDepth` 2 / 1 / 0; Low has 1). The building shader follows the view ray into each window opening and meets its side, head or sill, or the glass 4-18 cm behind the wall's face (a shop door 45 cm). The sum is the same at every distance, so nothing switches, and it adds no triangle and no texture. The sun's shadow of the head and jamb is worked out there too, as the shadow maps see a flat wall. 2 also gives whole shop bays with a door in every second one, sash, slider and single windows, and brick on end over windows (`OsdsFacade` then leaves out its own heads). In the tile builder: `RealPaint` holds a mapped web color to what paint can be, `RowsUnderGround` leaves out windows the ground covers, and the plinth stops at shop doors (`ShopDoors`, the same bays as the shader: change both together). The shader part is live; the rest follows when a tile is built.
- **Wear and ground switches**: `osds.World.RoadTone` (old blotches with 0), `osds.World.WallStain` (0 old, 1 by material, 2 none), `osds.World.SteepGround` (0 the photograph straight down cliffs).
- **Lots, sharp ground and bump (4.3)**: `osds.Ground.Lots` (`World/OsdsGroundLots`; 1 parking lots and yards are pavement, read from the sharp photograph near buildings plus mapped parking from the helper's `buildings` reply, and the photographed cars on them are faded; 0 the 4.2 unmapped ground, which the ground shader drew as grass). `osds.Ground.Upscale` (`World/OsdsGroundUpscale`; 1 the near ground photographs at 4096 px, about 0.11 m a pixel, made on the card while a place loads, kept in Saved/NeuralDetail) with `osds.Ground.UpscaleSeconds` (30: the most extra loading). `osds.Ground.Bump` (1 relief from the sharp picture's marks by ground class within 25 m; 0 flat; live). Timing: `scripts/ground-upscale.ps1 -Tiles x_y,...`.
- **State photographs (4.3)**: `osds.World.StatePhotos` (`World/OsdsStatePhotos`; 1 the ground near the car fades from NAIP to the sharpest free photograph of the place, listed in `data/imagery/sources.json`; 0 NAIP and its AI sharpening as before). A 4096 px tile takes 10.7 MB of video memory, as an AI-sharpened one does, and about 4 MB of download and disk (estimate, 2 bits a pixel); 2048 px takes 2.7 MB and about 1 MB. 3 inch sources are asked for at 4096 px too: at 8192 a tile would take 43 MB, 2 GB for 49 tiles. `osds.World.StatePhotosBrown` (0.8): a picture with a larger share of the green ground winter-brown is not used (and is judged again when the number goes up). A picture is fetched before its tile is built and waits as `photo-....new` until it is judged (`Want`, `Next`); the log gives the wait for a place at the server and the server's own time apart. One tile from each source: `python -I scripts/probe-imagery.py`.
- **Palms** (`BuildPalms`). Where coconut palms grow outdoors (`IsCoconutPalmRegion`: South Florida's coasts and the Keys, Hawaii), lawns and parks get one about every 10.5 m (42 % of a jittered grid), never on a path, within 2.5 m of a carriageway, in water or in a building: a 7-16 m curving, leaning trunk with a swollen bole (6 sides, 10 rings) and 16 drooping fronds whose leaflets hang in a V. The fronds are cards cut by the masked, two-sided foliage material (`M_OsdsFoliage`, two-sided foliage shading). About 500 triangles a palm. Since the first optimisation pass the palms are six shared static meshes (`UOsdsWorldResources::PalmMeshes`, built once at start with a full build, so they get distance fields and their shaded sides take Lumen's sky light instead of reading black) placed per tile as instances (variant, yaw, scale); a capsule round the bole is their collision. That took about 107 000 triangles out of each Miami tile's mesh and collision. Their cost on the GPU (about 0.7 ms at High in the driver's seat) is the masked leaflets' overdraw, not shadow caching. `osds.World.Palms 0` builds tiles without them, for measuring.
- **Street lights** (`BuildStreetLights`, `AOsdsWorldStreamer::UpdateNightLighting`). Poles every 33 m behind every built-up edge of public streets, staggered side to side and anchored to the world so the rhythm crosses tile seams: 5.2 m light-grey posts with small lanterns in the district (as in the reference frame), 8.5 m davit-arm LED heads elsewhere. At night the 24 lamp heads nearest the car each get a real spot light (1800 cd straight down, 3000 K, no shadows); the lenses, lit windows (about a third of the rooms, warm and uneven), shop interiors (most lit, brighter toward the ceiling) and neon follow the sun through each tile's `Lights` parameter: off above 2 degrees of sun elevation, full below -4.
- **Markings** (`OsdsLanes::Parking`, the tile builder's markings). Built-up streets with room keep a 2.4 m parking lane on each edge (two-way from 10.8 m; one-way from 7.8 m, or one side from 5.4 m), with a solid line and stall ticks every 6.7 m; the travel lanes and the car's start lane sit between them. Junction approaches in town get continental crosswalks (0.6 m bars and gaps, 3 m deep, 1 m back from the crossing road). Ocean Drive now reads as one southbound lane between two parking lanes.
- **Asphalt** darker (tint 0.085) and less speckled (the aggregate photograph at 45 % instead of 85 %). **Park and beach**: where the land cover says lawn or sand, St. Augustine turf and Miami Beach's pale shell sand lead and the 10 m/px photograph only shades them.
- **Sky and camera.** Exposure compensation +0.2 (was +0.7), local exposure highlight contrast 0.55 and shadow contrast 0.95 (were 0.8 / 0.8), aerosol scale height 0.7 km (was 1.2): the sky overhead is the deep blue of the reference and shadows are hard; the horizon toward the sun is still paler than the photograph.
- **Low beams** (`Presentation/OsdsLowBeamPattern`). Each head-lamp spot light carries a light function: a sharp cut-off 0.57 degrees below the horizon on the oncoming side rising at 15 degrees on the curb side, the hot spot just under it and to the curb side, a dimmer foreground and 1.5 % spill. Unreal 5.8 renders a spot light's light function into the light-function atlas in light space, so the pattern is written in the projective UV it gives (u up, v across) and the cone's tangent; world position is not available there. `round2-lowbeam-*-x6` compare the beam (six times as bright, `osds.Lamps.BeamScale 6`) with and without the pattern: without it the palms and fronts above the horizon are lit, with it they are not. Beyond 25 m a lamp 65 cm up lights the asphalt at a grazing angle (illuminance falls with distance cubed), so on a lit street the beam reads as a short pool, as it does in reality.

Still unreal after round 2, worst first: the buildings are still extruded footprints with every hotel the same recipe (no individual names, no vertical fins or porthole windows, no roof-top signs, no corner wraps), and their ground floors have no cafe tables or umbrellas; there are no people, parked cars or traffic; the palms' shaded sides read nearly black against the light (the runtime meshes have no distance fields for Lumen's sky occlusion) and the crowns are lighter and more see-through than real ones; the night sky is black where Miami Beach's sky glows orange-grey; lit windows sparkle with reflection noise; the cockpit items (7) are untouched.

### Rooms behind the windows (11 November 2026)

By day every pane was a flat dark mirror and the porch glass a black band. The building shader now traces a room behind each window (interior mapping): the cell is the window bay across, the storey up and 4-6 m deep (shops 7-9 m, porch lobbies 1.8 m bays). The view ray from the pane, in the facade frame (along the wall from `ddx`/`ddy` of the local position against UV0.x, up, into the wall), meets the back wall, a side wall, the floor or the ceiling, so the room shifts with parallax as the car passes. Rooms vary per window: off-white to beige walls (some in the facade colour), wood or tile floors, a sofa, desk or shelving along the back wall, a picture on some; shops have shelving up their back wall. Homes get venetian blinds let down part way (slats averaged with distance) or curtains drawn in from the sides. The room is emissive in physical units: daylight through the glass falls from about 5000 lux at the pane (a daylight factor of 10-20 %) to about 1000 lux at 5 m, shops add 700 lux of lamps all day, lit homes 130 lux at night; the pane passes 85 % (tinted panes a quarter) and keeps its specular reflection of the street. With the scene exposed for daylight (about EV 15) the rooms read as dim, detailed interiors, as through real glass by day. At night each lit room has its own lamp level (homes 25-260 lux log-uniform, one in eight a 6 lux television glow; shops 175-900 lux) and a lamp under the ceiling in the middle of the room lighting it by inverse square (normalised at 1.5 m; shops evenly, for their rows of fixtures), so lit windows show a room instead of clipping to one flat white. The facade branches only record the window (`rPane`, its cell and seed); the room code runs once after them. The building HLSL is two string literals because MSVC caps one at 16 KB.

### Tiles draw as static meshes (11 November 2026)

A tile's procedural mesh went through Unreal's dynamic draw path, which virtual shadow maps cannot cache: it was rasterised into the shadow pages every frame. Now the tile build's worker thread also fills a static mesh's render data (`OsdsTileBuilder::MakeRenderData`: positions, tangents, two UV sets, colours, one section per layer, GPU-only buffers), and the game thread only wraps it in a `UStaticMesh` and uploads it (installs stay 30-90 ms). The procedural mesh keeps the collision and is hidden. High in the driver's seat went from 70 to 76 fps, the chase view from 85 to 91. Tried first and dropped: Unreal's own mesh build (`BuildFromMeshDescriptions`), which in editor builds would also have given each tile a mesh distance field for Lumen, but held the game thread 0.6-1.3 s per tile, a visible hitch whenever a tile streams in. So reflections of the street (mirrors, shop glass) still show only the sky.

### Windows at night (11 November 2026)

The building shader draws each window's state (lit or dark, tint) from a sin-hash of the window's cell and the building's seed. The seed arrives as a vertex attribute, constant per building but interpolated a few 1e-7 off across a triangle, and the hash amplifies it by about 1e7, so pixels of one window drew different numbers: half-lit, speckled windows at night, shown by elimination (not Lumen reflections, `r.Lumen.Reflections.Allow 0`; not Lumen GI, `r.Lumen.DiffuseIndirect.Allow 0`; still in a still frame). The shader now quantises the seed to 1/4096 before any hash, as does the palm frond shader. Lit interiors were 2-12 nits, so the pane's reflection of the dark street won; they are now shops 60-150 and rooms 15-45 cd/m2 (a shop lit to 500-1000 lux, a room to 100-300), with a lit pane rough (its light, not a mirror), and the porch storefronts 80. Window edges, frames and mullions are filtered with `fwidth`, fading to their average where thinner than a pixel.

Art Deco street fronts are their own surface kinds (`DecoFront` 12 with shops, `DecoUpper` 13 above a porch), which the shader treats as facades and, at night, washes in coloured light: one uplight every 3.6 m (a cone widening 0.28 m + 0.2 m per metre of height), falling off over 5 m, about 310 lux at the base reflected by the stucco's albedo, in one of five colours (pink, violet, cyan, teal, warm white) on three hotels in five, from the building's seed. Reference: Ocean Drive at night is lit by its facades' coloured floodlights and neon more than by its street lights.

- [Ocean Drive at night: lit shops and coloured hotel fronts](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/round2-night-street.png)

- [Before: speckled windows](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/round2-night-fronts-before.png)

- [After: shop windows and rooms lit evenly](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/round2-night-fronts.png)

### Sky glow (11 November 2026)

The night sky over Miami Beach was black. `AOsdsEnvironment::SetSkyGlowLuminance` takes the glow at the horizon in cd/m2; the world streamer sets it from the street lights in its ring (300 or more lamps, as in the nine Ocean Drive tiles: 0.06 cd/m2, the bright end of measured big-city horizons; open country: none). It is drawn after civil twilight as a height-fog layer whose in-scattering is the glow's warm colour. Its depth was first 0.02/km over a 1 km scale height, which left the zenith at 2 % of the horizon (about 1 mcd/m2, a sky-quality-meter reading near 19.8 mag/arcsec2, a rural sky); since 11 November it is 0.1/km over 1.6 km (optical depth 0.16 straight up), so the zenith is about 15 % of the horizon, 9 mcd/m2 or about 17.9 mag/arcsec2, as measured over Miami, while anything 300 m away gains only 3 % of the glow. Volumetric fog now runs only when there is real mist, so the glow costs nothing. On screen it is subtle, as the eye sees it: the horizon turns a dark warm grey and the Lummus Park palms stand out against it as silhouettes.

### The dashboard clock (11 November 2026)

The roadster's clock showed the "2:15" painted in its display texture. A car profile can now name a `clock`: the author material, the digits' box in the texture, a point of plain LCD background and whether the mesh shows the texture upside down (the roadster's does: the texture says 5:12, and a seven-segment 5 upside down is a 2). `OsdsCarClock` replaces that material with one that clears the box and draws the local time in seven segments, 12-hour and right-aligned like the real clock, updated each minute from the environment's clock and place: US zones by their approximate boundaries, US daylight saving time except in Hawaii and Arizona (`OSDS.Presentation.CarClock`). The material is flagged for Nanite: the display is a section of a Nanite cabin part, and without the flag the whole cabin part fell back to its coarse proxy. The radio's own display (another texture) still reads 2:15. The roadster's cluster numerals and ticks and the console labels (author material `white`) now take the gauge role, a 25-nit backlight that daylight in the cabin drowns and night shows ([`docs/images/unreal/round2-night-cockpit-gauges.jpg`](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/round2-night-cockpit-gauges.jpg)); the needles are still unlit.


The same mesh maps the texture a second time, wrapped (V -0.91..0), onto the radio's LCD below; the box was tested on the raw UV, so the radio kept the painted 2:15. The shader now tests the box on `frac(UV)`, and where the profile gives `radio_mhz` the wrapped copy shows that FM station instead of the time (the roadster's clock is its own unit above the radio): hundreds, tens, ones, a decimal point and tenths in the same seven-segment cells, 91.3 (WLRN, Miami) on the roadster.

- [The roadster's console at 11:00: the clock and the radio at 91.3](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/round2-clock-radio.png)
### Engine sound (11 November 2026)

`FOsdsInlineFourSynth` is `godot-final:game/InlineFourSound.gd` ported sample for sample (the same tables, smoothing, limiter, pops and random sequence): a pure DSP class, testable without a device, at 22.05 kHz mono. `UOsdsEngineSoundComponent` is a `USynthComponent` around it: the vehicle hands it the physics' engine speed, combustion, shaft load, pedal and stall state each frame (`SetEngineState`, under a lock) and the audio render thread pulls buffers. It is not spatialised; the pickup is the Godot filter choice, the cabin in the driver's seat and the exterior otherwise. Its volume is 0.25 (the Godot Engine bus at -6 dB and its trim at -6 dB). It plays for the driven car while sound is on (M), not for electric cars, and not without an audio device (headless runs). Nothing flows back into the physics. `OSDS.Audio.InlineFour`: the fundamental is rpm / 30 with no half orders, the outside is brighter than the cabin, full load is louder than idle, a stall is silent within half a second, the limiter cuts and fires, and the idle cabin's orders 1-10 are 0.9 dB (median) from the Godot voice's and 4.5 dB from the recorded interior of an idling roadster (Freesound 523351). A car whose profile carries `engine_sound` (`layout: v8_crossplane`, the bank of each firing event in firing order, the two pipes' gains) gets a cross-plane V8 instead: the phase runs over the whole 720-degree cycle (rpm / 120), the exhaust table holds eight events (one period of the inline four's tables each) scaled by their bank's gain (eased in over an event's first fifth, so there is no click), and intake and the breath window follow each event. With one pipe at 0.62 of the other (an estimate) the uneven bank intervals of a cross-plane crank (90, 180, 270 degrees) put energy at the cycle orders between the firing harmonics: 13 % of the firing order at a 900 rpm idle in `OSDS.Audio.CrossPlaneV8`, and none with equal pipes. The Sixties Convertible (289 cubic inch, 1-5-4-2-6-3-7-8, cylinders 1-4 on the right bank) and the Mid-Engine V8 (1-8-7-2-6-5-4-3, odd cylinders on the left) use it.

`FOsdsRoadNoiseSynth` is `RoadNoise.gd` (with the feel/slip-haptics-audio tyre layer and the audio/no-wind level) ported: the road layer (tyre hiss, gravel crunch, rumble, and per-tyre scrub, squeal and skid from the normalised slip of `OsdsHaptics`) under a tanh limit of 0.90, the wind under 0.85, mixed at the Godot bus gains (road -8 dB, wind -30 dB) in `UOsdsRoadNoiseComponent` (stereo, 22.05 kHz). The vehicle feeds it the ground speed, mean surface grip, wheels on the ground, a roughness from the high-passed suspension travel rate, and each tyre's slip, load over the reference corner load and contact-patch sliding speed (ground speed times the combined slip). The Godot Cabin bus's 2.4 kHz low-pass is a biquad in both components, on in the driver's seat. Worst case at the output: engine 0.236 + road 0.358 + wind 0.027, under 1, so nothing clips. `OSDS.Audio.RoadNoise` ports `checks/RoadNoiseCheck.gd`: asphalt 30 m/s -16.6 dBFS before the bus (Godot: about -16), tyres at s 1.1 / 1.5 / 2.0 -17.3 / -14.7 / -13.2 dBFS (Godot: -17 / -15 / -13), the squeal's spectral peak at 925 Hz, nothing from the tyres on gravel, the road unchanged while no tyre slips, the cabin 15 dB down at 5 kHz.

### Mirrors (11 November 2026)

The mirrors cannot come from Lumen: the street tiles have no mesh distance fields, so glass reflects only the sky. Instead, from the driver's seat (not in the chase or scenic views, where the mirrors are a few pixels), one `USceneCaptureComponent2D` at the driver's eye looks straight back with a 100° lens into a 768 x 320 HDR target, every third frame (`osds.Mirrors.Interval`), the car itself hidden. The mirror material (`OsdsCarMirror`, emissive, 85 % reflectance) reflects each pixel's view ray off its glass and looks that direction up in the capture, so the three glasses share it; parallax between the head and the mirrors is small next to the street metres behind.

The glass is not the model's own surface: the rig finds each mirror glass's centre (`OsdsCarModelRig::MirrorCentresCm`: left door, rear-view within 30 cm of the centreline, right door), and each is set the way a driver sets it, from the eye: the rear-view so the line to it reflects straight back (1 % down), the driver's door mirror 12° outward, the passenger's 18° outward and convex with a 1.3 m radius (US practice). A pixel belongs to the nearest centre. With the model's own normals the rear-view showed sky, because the authored mirror is aimed for a different seat.

Cost at High: a capture with everything on was 4.7 ms (global distance field 0.75, volumetric clouds and their shadow map 0.9, virtual shadow maps 0.66). The capture turns off clouds (the mirror's sky is the atmosphere alone), distance-field AO and shadows, ambient occlusion, contact shadows, volumetric fog, bloom, motion blur and anti-aliasing, and Lumen: 3.3 ms, of which the global distance field (something still asks for it) is 0.74. Every third frame that is 76 to 72 fps in the seat. Show flags have to go in as `SetShowFlagSettings`: registering the capture rebuilds `ShowFlags` from them.

- [The roadster at 23 mph on Ocean Drive: the rear-view mirror shows the street behind](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/round2-mirrors-cockpit.png)

- [The rear-view and driver's door mirror enlarged](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/round2-mirrors-detail.png)

### Moving traffic (11 November 2026)

`AOsdsTraffic` (spawned by the streamer in drawn runs) keeps `osds.Traffic.Cars` (20) `AOsdsTrafficCar`s within 260 m of the player's car: each is a car body from the parked-car pool and colours, moved kinematically (a blocking box the player can hit) and posing its wheels through `IOsdsWheelStateProvider` (roll from distance, steer from the yaw rate by a bicycle model, brake lamps, lamps at night). A car's path is a tile's road ribbon driven in a direction: its pose is the ribbon's centre line offset by `OsdsTrafficModel::LaneOffsetM`, the rightmost travel lane the markings draw (`OsdsLanes::RightLaneCentreM`, inside any parking lane on the driver's right; on a two-way street mirrored per direction), at the carriageway's height. A ribbon follows its street through junctions, so a car decides at each junction along it (`OsdsTrafficModel::NextDecisionS`: the centre of the next run of stations another carriageway cuts, `FOsdsRibbonSide::Cut`) and at its end: 45 m before, it picks among straight on (weight 3) and the public ribbons whose carriageway is within reach of that point on this or a neighbouring tile (`GatherSegments`), either direction the one-way rules allow, no U-turns, a turn weight 1; there it moves onto the new ribbon and eases the position and heading jump out over about 0.7 s, so a turn reads as a curve. Junctions have no signals in the bundled data (the tiles' `street_objects.signals` are empty; the Godot client fetched them live), so they run as US junctions without signals do: an approach stops when the crossing road ranks higher (a stop sign on the minor road) or ranks the same and neither is a major road (an all-way stop); the stop line, the crossing road's half width plus 2.5 m before the junction, is a stopped car 2 m past it to the IDM, so the front bumper stops on the line; stopped, the car waits at least 1.2 s and until no moving car is within 10 m of the junction, nothing that will not stop is due within 5 s, and no car waiting at the junction stopped before it. The tile builder draws the same rule (`OsdsLanes::ApproachStops`): where another public carriageway starts to cross a ribbon's centre line, an approach that stops gets an 18 in white stop bar across its travel lanes (two-way: the driver's half, inside the parking lane) `OsdsLanes::StopLineSetbackM` (5.25 m: the crosswalk's 1 m setback and 10 ft, then 4 ft, MUTCD 3B.16) before the crossing carriageway, and an R1-1 stop sign (`OsdsTileDetail::AddStopSign`: 30 in octagon, 0.75 in white border, STOP in 10 in block strokes, bottom 7 ft above the curb, 2 in galvanised square post) on the driver's right behind the curb; the traffic's stop line is the same distance from the crossing carriageway's edge. About 280 signs stand on the four Miami Beach tiles round the start (logged per tile). Every car also brakes for any car (not one waiting at its line) or the player within 3 m of its path in the next 2.5 s (8-25 m). A drive capture logs the counts every 5 s; on Ocean Drive: `20 cars, 19 moving, 0 waiting at stops, 1 standing elsewhere ... 15 ribbon changes, 11 stops passed` after 25 s. Speed: the class's usual US limit times 0.9-1.1, capped into a turn so the car brakes at 1.5 m/s^2 to 7 m/s (30 degrees) .. 4.5 m/s (90 degrees); the Intelligent Driver Model (a 1.4, b 2.0 m/s^2, s0 2 m, T 1.4 s) behind the nearest car or the player within 1.9 m of its lane line and 80 m ahead. Cars spawn on a random public ribbon 60-260 m away and out of the camera's view (anywhere from 25 m in the first 3 s), never within 15 m of another, and leave beyond 320 m or when their tile unloads. A drive capture logs every 5 s, for example `20 cars, 20 moving, mean 12.7 m/s, 4 ribbon changes`. `OSDS.World.Traffic` checks the model: free acceleration, settling at the leader's speed 17.6 m behind at 10 m/s, stopping short of a stopped car, mirrored lanes on a two-way street, one centred lane on a narrow one-way street with parking, the limits. Lanes: `OsdsLanes::TravelLanes` gives the lanes the markings draw in one direction (count and width), and `OsdsTrafficModel::LaneOffsetM` lane k from the right; each car keeps a lane (random at spawn), leaves one that ends, moves to the right lane within 80 m of a right turn and the left of a left turn, enters the nearest lane of the road it turns into, and passes a slower car (gap under 35 m, closing faster than 1 m/s) on the left, else the right, when the target lane is clear 15 m behind and 25 m ahead, at most every 6 s and not within 60 m of its next junction. The sideways step eases out with a 1 s time constant, and the car's heading follows the sideways speed. A car turning left (more than 30 degrees, not at a stop) within 25 m of its junction gives way: while any car or the player heading the other way (heading within 45 degrees of opposite, faster than 1 m/s) would reach the junction's centre within 4.5 s, a stopped car 2 m past the centre holds it there; the drive log counts `left-turn yields`. Heard: within 40 m of the camera a traffic car plays its own `UOsdsEngineSoundComponent` (the exterior pickup, a V8 where its profile says so, none for the Electric Sedan), spatialised with the natural-sound falloff from full level within 3 m, at the player engine's -12 dB; its engine speed is 750 rpm plus 80 rpm per m/s plus 600 per m/s2 of acceleration (an automatic in a tall gear), its combustion and shaft load follow the acceleration. Usually one to three cars are heard; `osds.Traffic.Sound 0` silences them. Not yet: signals (no data bundled).

- [7th Street toward Ocean Drive: the stop sign on the corner](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/round2-stop-sign.png)

- [The sign, enlarged](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/round2-stop-sign-detail.png)

- [From above: traffic following the player's roadster down Ocean Drive](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/round2-traffic-top.png)

### Parked cars (11 November 2026)

The tile builder walks each parking lane between the painted stall ticks (one 6.7 m stall per pair, on the same world-anchored phase as the ticks) and keeps a little over half of the stalls (58 %, a hash of the stall's world position, so a stall is always taken or always free), none within 12 m of a crossing road (MUTCD: no parking within 20 ft of a crosswalk). A car stands 25-40 cm off the curb, facing the traffic on its side (on a one-way street, its direction), turned up to 1.5° off true. The tile places them three a frame across the tiles (`PlaceParkedCars`) as `AOsdsCarPresentationActor`s attached to the tile (so they ride the floating origin), each with a box round its body for collision; about 800 stand on the four Miami Beach tiles round the start.

Which car: the bundled models that have a fitted presentation: the roadster and the Sixties Convertible about 10 % each, and three of the traffic models, which have no driving data and are fitted to the dimensions in their profile's `parked` block (the maker's wheelbase, track and tyre size): Electric Sedan 25 % and Family Minivan 25 % (its lamps, front and back, are one textured material, drawn as authored). `OSDS.Presentation.Rig.ParkedCars` checks that each fits within 4 % of its published length. The Compact SUV (2023-2025 dimensions; its body is the `paintBlue` material, the other colour variants' paints cover a few triangles) joined later; it now parks at 30 %. The large SUV, large pickup and Mid-Engine V8 parked here until December 2026, when they were removed because their models came from other games (issue 211). Not used: the older sedan (one texture atlas, and its wheels merged into the body, so the rig cannot cut them free) and the full-size SUV (unnamed materials, still to be mapped). Colours: repainted in about the shares US cars come in (white 25 %, black 20 %, grey 18 %, silver 11 %, blue 9 %, red 9 %, a few green, orange and yellow); the Sixties Convertible's colour lives in its texture atlas and stays. A parked car draws less: no tick, nothing beyond 150 m, no part in Lumen's scene, and from 25 m its glass and lenses swap to an opaque copy (dark glossy glass, lenses in their colour) that itself stops at 80 m.

Cost: in single profiled frames the parked cars add about 0.5 ms (Lumen card captures). Measured on 11 November while the laptop's GPU was held to 28 W (driver: software power cap), everything ran about 2.6 times slower than in the table below, so the cost is given relatively: no difference with the mirrors off or capturing every frame, and 10 % with the mirror capture every third frame, which is still to be explained at full power.

- [Ocean Drive with parked cars, chase view](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/round2-parked-chase.png)

- [From the driver's seat: parked cars both sides, and in the rear-view mirror](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/unreal/round2-parked-cockpit.png)

### Frame time on the drive (11 November 2026)

RTX 2070 Super Max-Q, 1920x1080 full screen, parked at the Ocean Drive start at 11:00, `-OsdsDrivePerf`:

| Preset | Driver's seat | Chase view |
|---|---|---|
| Medium (58 %) | 94 fps, GPU 10.2 ms | 107 fps, GPU 8.9 ms |
| High (67 %, the default here) | 70 fps, GPU 13.7 ms (p99 frame 17.7 ms) | 85 fps, GPU 11.3 ms |
| Ultra (75 %) | 45 fps, GPU 21.5 ms | 59 fps, GPU 16.5 ms |

Round 2's world first measured 62 fps at High in the seat. `ProfileGPU` put 2.1 ms of its 15 ms in the volumetric cloud shadow map (at 384 texels and 24 steps, for a 12 % cumulus sky); High now marches a 192-texel map in 12 steps over 20 km (100 m texels, the same as before over 50 km): 0.56 ms, with no visible difference. The rest of the High frame: Lumen diffuse GI 1.9 ms, virtual shadow maps 2.1 ms (1.0 ms of it the non-Nanite tile meshes), TSR 1.7 ms, volumetric clouds 0.85 ms, base pass 0.5 ms.

### Known gaps

- The start is the rightmost lane's centre of Ocean Drive, which the bundled OpenStreetMap data draws one-way southbound.
- Only the bundled start has been captured; `-OsdsStart=` needs the helper.
- The drive's frame time at Ultra has not been measured (only the lighting lab's).
- Plan 04's slide-catch gate for the countersteer allowance still has to be run on the real car.
