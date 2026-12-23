# Technical overview

All the details. The short page with pictures: [technical-overview.md](../technical-overview.md).

This is the short version. The [technical deep dive](../technical-deep-dive.md) has a diagram of all working parts and tells how each part operates in 2.0.3.

OSDS is two programs and a cache:

```
Unreal Engine 5.8 client (Source/OSDS)     map helper (Bun, helper/*.mjs)             public data services
world streamer · Chaos vehicle · environment    one process per job, no server             OSM/OpenFreeMap, USGS, USDA,
 worker thread ── "atlas tile X Y" ────────────▶ fetch · decode · convert ─── HTTPS ───▶   Overture, NOAA, NASA, …
               ◀── one JSON document on stdout ─ write PNG/JSON into the cache
data/tiles: the bundled offline start            %LOCALAPPDATA%/OSDS/map-cache
```

**The client** is an Unreal Engine 5.8 C++ project (`Source/OSDS`), rendered with Lumen and virtual shadow maps under a physically based sky. Everything it draws of the world is built at run time from data: there are no hand-placed levels. The details of every part, with what it looks like against photographs and what is still missing, are in [unreal-architecture.md](../unreal-architecture.md).

**The helper** (`helper/atlas.mjs` and its modules) is JavaScript compiled by Bun into one native executable. The client does not download map data itself: for each tile it runs the helper, which fetches and converts the public data and answers with one JSON document. The helper keeps a disk cache, sends at most two requests at the same time to each host, and waits longer and longer (15 s up to 6 h) before it asks a failed host again. The client itself downloads only the live weather, air, sea and tide data, the road counts and the photos near the place (`Live/OsdsLiveWorldSubsystem`), and, only with `-OsdsLive`, the place facts (`Knowledge/OsdsPlaceGraphSubsystem`). The offline start (24 tiles around Ocean Drive, Miami Beach) is bundled in `data/tiles`.

**The world.** Web Mercator zoom-16 tiles (about 550 m at Miami Beach) stream in a ring around the car, built on worker threads and installed one per frame; a floating origin keeps the car near the origin. Each tile becomes one procedural mesh with a section per layer: terrain conditioned under the roads, road ribbons from the helper's fitted road profiles (crown, curbs, gutters, sidewalks), markings, water, buildings, props and foliage. Buildings follow the plan of the place knowledge graph (style, palette, wall material, windows by wall, a door on the street side), trees stand where the canopy height map shows a crown in the colour of that crown in the aerial photograph, palms grow where coconut palms grow, street lights stand behind the curbs. Surface look comes from code-built materials reading CC0 detail photographs and the aerial photograph, with world-anchored coordinates so nothing repeats at tile seams.

**Where a tile is missing.** The far land (45 km round the car) is a coarse mesh, up to 46 m off. Near the car's way, and in and beside a hole in the built tiles, its part in a missing tile's square is redrawn as a grid that starts at the built tiles' edges, at their ground or their water, and is the far land's own height again on the far sides (`AOsdsRegionalTerrain::StandInSquares` and `AddStandIns`; `osds.World.FarLandMeets 0`: as in 4.3). The other missing squares of the outer ring stay the far land's. A grid has no road, and the collision under it is still a flat slab. Tiles are asked for along the road the car is on, as far as it is built and then straight on (`FOsdsTileManager::SetRoad`; `osds.World.RoadAhead 0`: along a straight line from the car). A tree is one shape at every distance (`osds.Trees.One`); with `osds.Trees.One 0` it changes level, and one level stays whole (`AOsdsTrees::LevelFade`; `osds.Trees.WholeFade 0`: both share the pixels). Not yet seen in game.

**The car.** The physics is Chaos at a fixed 360 Hz. A physics-thread callback evaluates each wheel's contact, suspension, tyre slip (combined), engine, clutch, gearbox and differential in SI units from the canonical car files in `data/cars`, and applies one force and torque to the body. Automated benches (`OSDS.Vehicle.*`) hold every car to its published 0–60 mph, 70–0 mph and skidpad figures, check static loads and lift-off stability, prove convergence from 60 to 720 Hz and repeat whole runs bit for bit. The car you see is a downloaded glTF model rigged at load time (wheels, steering wheel, lamps, materials by role). Car data and calibration are described in [cars.md](cars.md).

**Light.** The sun and moon are computed for the place and time; illuminance is in real units (a clear Miami noon is about EV 15.6) and the camera exposes like a photographer's within a band around a grey-card reading. Night has street lights (a pool of real lights near the car), lit windows, neon and low beams with a photometric cut-off.

**Traffic and aircraft.** Traffic is on since 4.2 (`sc.Feature.Traffic`, 1 by default; Off, Reduced or Full in the menu). Aircraft are off (`sc.Feature.Planes`, 0 by default).

**Privacy.** No telemetry, analytics, accounts, keys or crash reporting. The only network traffic is the requests to the public data services listed in [data-sources.md](data-sources.md), with one generic User-Agent (the game's name, version and public page). The data services see the area that a request asks for, as any map does; nothing else about you is sent.

The Godot client this replaced (1.x releases) is at the git tag `godot-final`; [unreal-migration-ledger.md](../archive/unreal-migration-ledger.md) maps every Godot file to its Unreal successor.
