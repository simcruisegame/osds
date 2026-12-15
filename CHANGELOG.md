# Changelog

The short version of each release, newest first. Every release has full notes in [docs/release/notes/](docs/release/notes/). OSDS was called SimCruise up to 2.0.3 and Sunday Driver up to 1.0.8 ([history](docs/history.md)).

## Unreleased

- Five race cars to drive: a stock car, an oval open-wheel car, a Le Mans prototype, a GT1 car and a formula car. They are generic cars with no series, team or sponsor names, on open-licence models (CC BY 4.0, credited in CREDITS.md). Mass, size, engine and top speed come from published class figures; grip, gearing and the three bench targets are estimates, and no measured road test exists for them (see `lab/cars/race-cars-research.md`).
- Two parked-car models are gone: the Ford F-150 Raptor and the Jeep Grand Cherokee SRT8. Their Sketchfab pages said they came from other games (Need for Speed Heat and Need for Speed World), so their CC BY label could not be trusted. Their parking share goes to the Model 3, Odyssey and CR-V.
- The Corvette C8 is out of the car list and the traffic for now: its body also came from another game (Forza Horizon 4). Its physics data, sources and tests stay, and it returns when a clean model exists. A saved choice of it starts in the Miata.
- Maker emblems and names are painted out of the car textures (Mustang, Accord, CR-V, Odyssey, Mini, Camaro).

- Races end as real races do: once the winner takes the chequered flag, every car finishes the next time it crosses the line, so a lapped car no longer has to drive the lap it is down, and the result lists it as "+1 lap". The order is laps first, then time with penalties (FIA WEC: the distance each car covered up to the flag). A white flag shows on the race card on your last lap (a lapped car's too, once the leader has begun it), a chequered flag at the finish, and the fastest lap of the race is marked in purple in the result.
- Track limits in a race: cut a corner with the whole car off the track and gain by it, and it counts as an offence. The first two are warnings, the third the black and white flag, and the fourth and every one after a 5 s penalty, as Formula One does it. Running wide gains nothing and never counts. The penalty shows on the race card and is added to your time.
- Engine sound follows each car's own torque: a light pedal in the big-engine cars no longer sounds like full throttle.
- The 1965 Mustang's steering wheel hub now turns with the rim and spokes.
- Hold View (or R) for 0.4 s to restart the drive; a ring on the HUD fills while you hold. A tap still puts the car back on the nearest road.
- The pause menu always opens on the Drive page, on its first row: Menu, Down, A restarts.
- Lap times no longer change when the game stalls or runs in slow motion: the lap clock counts the 1/360 s physics steps. A stall no longer voids a lap with "timing gap".
- Tyre card: larger text (26 px and more at 1080p) and a state word, COLD, OK or HOT. Racing line: the brake band is wide dashes and the ease-off band has gaps, so the bands differ by shape and not only by colour.
- Banked ovals: the racing line's speed plan and the race drivers use the banking and the slopes (Daytona, default car: planned lap 68.5 s, 80.8 s on a flat road). Road courses are still planned flat.
- "Version X.Y.Z is available" on the pause menu now has a row, Get the new version, that opens the release page in your web browser (only pages of the project on GitHub). Settings has Check for updates to turn the one request per start off. The request gives up after 5 s.
- For developers: a frame longer than 50 ms logs one HITCH line that names what ran (tile install steps, tiles evicted, trees, signals, guard rails, parked cars, garbage collection). `scripts\framecheck.ps1 -Watchdog` fails on any such frame in two fixed drives. `scripts\latency-check.ps1` measures stick-to-picture delay at a 30 fps cap against a 100 ms budget.
- Docs: trigger rumble is not sent on XInput (the controls page said it was).
- Restart in the Drive menu: in a race, the same race again from the grid; at a race track, back to the start box, stopped, with the lap clock cleared; anywhere else, back to where the drive began.
- The start box has a beacon: a chequered lantern on the box and a 600 m beam of light out of it, seen from about 2.5 km (where the track's lap clock turns on) and hidden within 30 m; the floating START BOX label now shows only within 150 m. No measurable frame cost (Laguna Seca pre-flight p95 30.9 ms before, 30.0 ms after).
- Fewer stalls in forests: each map tile keeps its planted trees and draws them with its own instance batches, so a new tile plants and builds only its own (Tail of the Dragon: tree work per new tile 100+ ms -> 5-20 ms; frame check p99 72 -> 32 ms, stalls over 100 ms 14 -> 1). The tree log line gives planting and installing ms.
- Houses where the map has none: on streets where OpenStreetMap has no buildings, the game now adds the buildings Microsoft traced from aerial photos (through Overture, ODbL), skipping any that touch a mapped building or a road. A Barnegat, NJ street that was empty lots now has 440 houses across 11 tiles. Their look is still the plain box style; regional house styles come next.
- Rural banks beside roads and race tracks no longer show saw-tooth ridges, and buildings beside a cut or a run-off reach down to the ground instead of floating (Laguna Seca start box).
- Streetlights stand where OpenStreetMap maps lamp posts, and none along roads it marks unlit; other roads are lit by rule (road class and whether the place is built up).
- Close-up ground scatter (grass tufts, dry grass, pebbles, low shrubs, rushes at the water's edge) within 40 m of the camera, read from the aerial photo; off by default (osds.World.GroundScatter 1) because the grass map covers the same need.

## 3.1.0 (2026-12-06)

**Race at the tracks, with a lap timer, hot tyres and new engine sound.**

- Track menu at the start box: hot lap against your ghost, or a race against 1 to 11 cars (Rookie to Ace), 1 to 20 laps.
- Lap timer with sectors, a live delta and best laps kept per car and track.
- Tyres and brakes heat up and cool down; pressure matters.
- The 2001 Miata is a 300 hp turbo build (estimate). You can add your own car as a folder.
- New engine sound in stereo for four cars; softer wind and road noise.
- The menu says when a newer version is out.
- Warmer daylight, a blue sky, seasonal grass, more ground detail, raised kerbs, better building edges.
- Two long frames removed; the sport jet has a new flight model and HUD.
- Known faults: the dashboard is too pale in some light, the jet's trails are faint, a small bump at Road America, no practice or qualifying session yet.

[Full notes](docs/release/notes/3.1.0.md)

## 3.0.0

**Four cars and 36 real race tracks.**

- Drive the Miata, Corvette C8, MINI Cooper S and, new, the Porsche 911 Carrera S, each tuned to real road tests.
- 36 real US race tracks (22 ovals, 14 road courses) in the pause menu, banked as published.
- Shade no longer black, real building materials, worn road edges.
- Road names on the HUD and the map.
- Tune power, gears and chassis per car.
- A sport jet at Salina, Kansas, for fun.
- Known issues: some shade still too dark, 14 tracks cannot be reached by road, the new engine sound and garage looks come in 3.1.

[Full notes](docs/release/notes/3.0.0.md)

## 2.1.1 (2026-11-18)

**Real ray-traced light, road wear and rounded corners.**

- **Ray-traced lighting** on High and Ultra: shadowed cabins, cars that sit on the road, streets with depth.
- **Presets retuned:** High for laptops like an RTX 2070 Max-Q (Auto picks it), Ultra for stronger PCs.
- **Road wear** from CARLA's decals: cracks, crack seal and stains on every road.
- **Rounded curbs** and curved street corners.
- Fixed: cars parked across side streets; a black band on the horizon; flat-looking overcast skies.
- Known issues: the rear-view mirror is still blocky; the Camaro's hood camera sits in its hood bulge.

[Full notes](docs/release/notes/2.1.1.md)

## 2.1.0 (2026-11-17)

**Two new cars, a drift handbrake, and CARLA art.**

- **New cars:** the **MINI Cooper S** (2015 F56, 6-speed manual, from the CARLA simulator's model) and the **1987 Camaro IROC-Z** (5.7 V8, automatic). Both calibrated against magazine tests.
- **Handbrake you can drift with:** it ramps on, locks the rears and works the clutch for you. Electric parking brakes (Corvette, Model 3) can't, as in real life.
- **Tyre pressure** per axle in the tuning menu (18-40 psi).
- **The Miata sounds like a Miata:** real exhaust and intake resonances, louder with revs, no pops on a stock car.
- **CARLA art:** traffic-signal poles and mast arms, roadside grass and bushes chosen per climate, brick and weathered concrete on buildings.
- **Trees pick their species from the aerial photo;** no more pines in Phoenix.
- Known issues: the Camaro has no traction control, as the real one did not: floor it and it spins (the test robot spun it on the Mackinac Bridge), so ease on; its model has no cabin (chase view from the seat); an occasional jolt at a map-tile border.

[Full notes](docs/release/notes/2.1.0.md)

## 2.0.4 (2026-11-17)

**Driving you can trust.**

- **The car holds its lane.** The front wheels point dead straight (they were always 0.03° off, so the car hunted); small road lips no longer push the tyres sideways; the driver's view stops swinging with every correction.
- **Stability control (ESC)** on the cars that have it in real life (Corvette, Model 3, F-150 Raptor, Grand Cherokee, Odyssey, CR-V): it brakes one wheel and eases the engine when the car starts to slide; the ESC light flashes. All six pass the US legal ESC test (FMVSS 126). Pause menu > Your car turns it off. The 2001 Miata and the 1965 Mustang never had it.
- **Manual with an automatic clutch** (new default): tap RB/LB to shift; the game works the clutch and blips the throttle. A rumble tick and a gear flash with each shift; a refused shift says the speed that gear can take.
- **Bridges are flat across**, the same in every map tile; a road under a bridge is no longer pulled up to it; no ground poking through the road at the Doraville test place (60 spots to 1).
- **Buildings from real data**: measured heights, what each building is and its storeys (Overture, the US National Structure Inventory), and the roof shape, wall colour and material mapped in OpenStreetMap.
- **Looks:** shadows lifted the way real cameras do; the AI-sharpened aerial photo fades in instead of popping; sealed cracks on older asphalt; roofs follow the map.
- **Bug hunt across the US**: the robot drives random places and 12 hard ones. Fixed: the car put in the lake instead of on the Mackinac Bridge, a building across the motorway there, bridge decks dipping at map-block cuts, hard launches stuck on the limiter, the Corvette skipping 1st to 3rd, `main` not building.
- Known issues: the Mackinac Bridge can still throw the car at one tile border; stacked interchanges (the High Five) may show steps between levels; small lips where some driveways join roads.

[Full notes](docs/release/notes/2.0.4.md)

## 2.0.3 (2026-11-15)

**A world that looks more real.**

- Trees take their colour from the aerial photo. Walls are brick, siding, block, stone, panels or metal. Windows and doors follow the wall.
- Each wheel knows its surface (asphalt, concrete, gravel, grass, kerb); you hear and feel it.
- Engines without a turbo lose power at altitude. The automatic shifts by road speed.
- Every menu works with the Xbox controller alone.
- About 2 ms of GPU back on Ultra. Sharper HUD digits.
- Moving traffic and aircraft are off for now; parked cars stay.
- The installer works on a clean PC (Visual C++ runtime, GameInput).
- Known issues: some bridges meet the road below at the same level; small lips where driveways join roads; ground over a lane edge at ~300 spots.

[Full notes](docs/release/notes/2.0.3.md)

## 2.0.2 (2026-11-13)

**A GPS and a new look.**

- GPS routes on the real roads, with a turn sign and a round map on the HUD.
- New pause menu: plan a route, famous roads, "Where to?".
- Seat & view menu, hood and far-chase cameras, look around with the right stick.
- Fixes: a car off the road no longer explodes; no road step at tile borders.

[Full notes](docs/release/notes/2.0.2.md)

## 2.0.1 (2026-11-13)

**Fixes from the first play test.**

- A less bright, more natural picture and a better field of view.
- Settings work with the pad; your own stick and trigger settings.
- The Miata's rear brakes no longer lock first; engine braking includes pumping loss.
- AI models left out of the download (smaller install).

[Full notes](docs/release/notes/2.0.1.md)

## 2.0.0 (2026-11-12)

**The first full Unreal Engine release.**

- Go anywhere in the US: roads, terrain, buildings and trees built from open data as you drive.
- Cars calibrated to magazine tests, with a data-backed tyre (TMeasy), aligning torque, live air and wind.
- Live weather, sea and tide; traffic that stops at lights; USB wheels.
- Tune your car; the game remembers your choices.

[Full notes](docs/release/notes/2.0.0.md)

## 2.0.0-preview.1 (2026-11-11)

**First Unreal build.** Ocean Drive in the 2001 Miata on Chaos physics, with traffic, engine sound, mirrors, parked cars and night lights. [Full notes](docs/release/notes/2.0.0-preview.1.md)

## 1.1.0 (2026-11-09)

**Last Godot release.** Mountain roads, bridges, five cars as data, Windows builds. The Godot code is at the tag `godot-final`. [Full notes](docs/release/notes/1.1.0.md)

## 1.0.8 and earlier (Sunday Driver)

See [docs/history.md](docs/history.md).
