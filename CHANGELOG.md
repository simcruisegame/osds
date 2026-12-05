# Changelog

The short version of each release, newest first. Every release has full notes in [docs/release/notes/](docs/release/notes/). OSDS was called SimCruise up to 2.0.3 and Sunday Driver up to 1.0.8 ([history](docs/history.md)).

## 3.0.0 playtest

**Four drivable cars, a cleaner world, and a sport jet.** The Road America bridge crossing, building and tree overlaps, cockpit mirrors, and controller atlas received fixes. Pick **Fly the sport jet** in the pause menu to start in Salina, Kansas. [Windows install and playtest notes](docs/release/notes/3.0.0.md)

**Road names on the map and HUD:** the HUD shows the name (and route number) of the road you are on above the speed, and the round map names streets along their roads, route numbers in plain plates, and towns and neighbourhoods, fewer of them as you zoom out (`osds.Hud.RoadName`, `osds.Hud.MapLabels` turn them off).

**DLSS upscaling on NVIDIA RTX cards:** the High preset renders 58 % of the picture and rebuilds it with DLSS (a transformer model), which is cleaner than the engine's TSR at a lower resolution and 3-5 ms cheaper on the RTX 2070 Max-Q laptop at 28 W. Other GPUs, and any PC without the DLSS file, keep TSR. The DLSS file is not part of the source: `scripts/fetch-dlss.ps1` fetches it, and a release carries it only when built with `OSDS_SHIP_DLSS=1` (NVIDIA's credit terms are the Owner's call, `licenses/NVIDIA DLSS.txt`).

**The steering wheel turns as one piece:** the Miata's wheel no longer splits in a turn (part of the rim stayed still while the rest turned), and on the Miata, Corvette and Mini the column stalks no longer swing round with it.

**Porsche 911 Carrera S (992) to drive:** pick it in the car menu. It drives like the tested car on the bench: 0-60 mph in 3.13 s (Car and Driver and MotorWeek: 3.0 s), 70-0 mph in 134 ft (136 ft) and 1.07 g on the skidpad (1.06 g). Its tyres now grip like modern summer tyres, the front no longer runs out of grip first, and stability control no longer acts in ordinary corners.

**Engines sound like engines:** the Miata, Corvette C8, Mini and 911 have a new engine voice built from what an engine does. Each cylinder's exhaust pulse travels through the header, pipe, muffler and tailpipe, which ring at their own fixed frequencies; no two engine cycles are the same; the intake breathes; and you hear direct-injection ticks, valves and the block. The 911 now has its own twin-turbo flat six (it played a generic four before). The Miata's idle is 3.6 dB from a real recording (6.7 dB before). [docs/engine-sound.md](docs/engine-sound.md)

**The engine is in a place:** you hear your car's engine in stereo. Outside, the road reflects it; in the cabin, the side glass, roof, windscreen and a short echo (about 70 ms) put the sound around your head, not inside it. The rev limiter cuts are no longer a fixed 14 Hz buzz. Engines grow louder as they rev, as real ones do (the C8 and 911 stayed almost flat), and full throttle no longer squashes the sound. `osds.Audio.EngineSpace 0` gives the old dry mono sound.

**Softer wind and road:** the wind is a soft rush, not a hiss. Its treble falls 12 dB per octave (6 before), both ears share half of it and its gusts, and it grows with the cube of the speed, as real wind noise does: faint in town, the same as before at 145 km/h. In the cabin the tyre hiss is 9 dB quieter and lower (600 Hz + 6 Hz per m/s), and the road's low roar near 100 Hz leads, as in a real car.

**Cleaner engines in the cabin:** the intake no longer makes a wall of noise over the engine (the 1-2 kHz noise is 11 dB lower), the Corvette keeps its V8 burble inside, and the 911 and the Mini no longer buzz (a turbo buffer bug).

**Road sound:** the tyres' air cavity hums (about 230 Hz in the cabin), the road roars low through the body, and on a concrete road you hear each joint, front axle then rear.

**Motion blur is back:** the gentle 2.x motion blur (`osds.MotionBlur.Scale` now defaults to 1; set it to 0 to turn it off). Car captures still switch it off on purpose.

**Smoother race tracks:** banked track sections no longer jump up at a Seam, where two map tiles meet (hard jolts at Daytona and Talladega), and a lap no longer has a step where it closes (Bristol).

**Short ovals lap properly:** the track line at Bristol no longer runs off into a side branch after a lap, so the automatic test driver stays on the track.

**Race tracks start at the line:** every track now puts the car within 25 m of its start/finish point, facing the racing direction (most were far away before, some facing backwards, and Road America found no start).

**Shade is no longer black on High and Ultra:** with ray tracing on, streets, buildings and parked cars now bounce light into shaded walls and under overhangs. Cabins and some tree shade are still too dark.

**Bridges hold across tile seams:** a deck whose road row lost its bridge flag at a tile border (Mackinac) now continues at deck height instead of dropping to the water.

**Race tracks hold at Seams:** each banked oval has one racing surface, the same in every tile, so Kansas no longer stops the car dead at a Seam or digs a trench beside turn 1. Walls stay off the track, and road courses meet the oval without a step.

**Rain you can see:** when the weather says rain, drops now fall round you and drift with the wind, not only a wet road.

**Trees move in the wind:** broadleaf and conifer trees sway with the local wind.

**Corvette differential:** the Corvette's rear Differential is now an Active lock, which the car's computer sets moment by moment under power (up to Chevrolet's published 2250 Nm; its response is an estimate).

**Gravel shoulders blend into the land:** rural shoulders and the verges of gravel roads grade into the terrain instead of ending in a lip or a trench.

**Street names on the map stay on screen:** a street's label sits on the part of the street you can see.

**Ultra sun shadows cost less:** coarser virtual shadow maps on Ultra (66 to 49 ms moving p95 in the forest replay on the build PC), with the same broad shadow pattern.

**Revisit a place offline:** set `OSDS_MAP_OFFLINE=1` to drive a place again from the saved map data, even after it has expired ([how](docs/unreal-building.md)).

**Grass from the aerial photograph (off by default):** `-OsdsAerialGround` puts grass where the photograph shows it.

**Cockpit and car:** the dash stays readable in daylight shade whatever the headlamps and mirrors do, and the blue square on the lowered Miata's steering wheel is gone.

**Buildings and junctions at Seams:** a building that crosses a Seam no longer leaves a false wall across the road, and the pavement is smoother where roads meet at a sharp angle or cross a Seam obliquely.

**Weathered walls:** generated facades stain differently from building to building.

**The road ahead keeps up at speed:** the faster you drive, the farther ahead map tiles load (ready 2-3 s before the car at 250-320 km/h in the test).

**Race tracks** (the race-tracks team):

- **Race tracks in the pause menu:** 22 oval tracks and 14 road courses across the US, from Daytona, Talladega, Bristol and Richmond to Watkins Glen, Road America, Laguna Seca and COTA. Choose one and you start on its start/finish straight, facing the way the races run, with no traffic.
- **Real tracks from the map:** the racing surface is OpenStreetMap's raceway, its loop length checked against each track's published length.
- **Banking as published:** Daytona 31° in the turns and 18° in the tri-oval, Talladega 33°, Bristol 26°, Dover 24° and the rest, raised on the outside and eased between turns and straights.
- **Walls, fences and lines:** SAFER barriers and catch fences on the ovals, a pit wall, the double yellow line at the bottom of the banking, the start/finish line, and red and white kerbs on road-course corners.
- Sources, figures and what is not modelled yet: [docs/tracks.md](docs/tracks.md). OSDS is not affiliated with or endorsed by any track or racing series.

**Tune your car: power and chassis.**

- **Horsepower and torque:** peak torque (lb-ft) and peak power (hp) with the curve on screen, rev limit, final drive and every gear ratio.
- **Chassis:** front and rear springs, bump and rebound damping front and rear, anti-roll bars, front and rear ride height, camber, toe and caster where the real car has the adjustment, brake bias and force, limited-slip lock on power and coast, tyre pressures, stability and traction control levels (On, Sport, Off).
- **See the effect first:** the menu shows the torque and power curves, an estimated 0-60 and top speed, and body roll per g before you drive. Six pages, LB / RB; all on the pad; saved per car.

[Full notes](docs/release/notes/2.2.0.md)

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
