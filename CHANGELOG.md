# Changelog

The short version of each release, newest first. Every release has full notes in [docs/release/notes/](docs/release/notes/). OSDS was called SimCruise up to 2.0.3 and Sunday Driver up to 1.0.8 ([history](docs/history.md)).

## Unreleased (3.1)

**Engines sound like engines:** the Miata, Corvette C8, Mini and 911 have a new engine voice built from what an engine does. Each cylinder's exhaust pulse travels through the header, pipe, muffler and tailpipe, which ring at their own fixed frequencies; no two engine cycles are the same; the intake breathes; and you hear direct-injection ticks, valves and the block. The 911 now has its own twin-turbo flat six (it played a generic four before). The Miata's idle is 3.6 dB from a real recording (6.7 dB before). [docs/engine-sound.md](docs/engine-sound.md)

**The engine is in a place:** you hear your car's engine in stereo. Outside, the road reflects it; in the cabin, the side glass, roof, windscreen and a short echo (about 70 ms) put the sound around your head, not inside it. The rev limiter cuts are no longer a fixed 14 Hz buzz. Engines grow louder as they rev, as real ones do (the C8 and 911 stayed almost flat), and full throttle no longer squashes the sound. `osds.Audio.EngineSpace 0` gives the old dry mono sound.

**Softer wind and road:** the wind is a soft rush, not a hiss. Its treble falls 12 dB per octave (6 before), both ears share half of it and its gusts, and it grows with the cube of the speed, as real wind noise does: faint in town, the same as before at 145 km/h. In the cabin the tyre hiss is 12 dB quieter and lower (400 Hz + 5 Hz per m/s), and the road's low roar near 100 Hz leads, as in a real car.

**Cleaner engines in the cabin:** the intake no longer makes a wall of noise over the engine (the 1-2 kHz noise is 11 dB lower), the Corvette keeps its V8 burble inside, and the 911 and the Mini no longer buzz (a turbo buffer bug).

**Fuller V8 and flat six at high revs:** the Corvette's and 911's two exhaust banks no longer cancel their main tone (the far tailpipe was a little too late), so full throttle is a solid roar, not a hollow lump; the Corvette's idle lope comes from uneven firing instead. At full throttle you hear the gas rush out of the tailpipe. In the cabin the Corvette's higher tones are no longer cut out on a cruise (two glass reflections made a 13-15 dB hole near 340 Hz).

**Lower wind and tyre squeal:** the wind rush is lower (540 Hz at 108 km/h, was 700 Hz) and a sliding tyre squeals lower and less like a whistle (550 Hz + 15 Hz per m/s of slide, was 700 + 25).

**Quieter wind:** the wind is 3 dB quieter (-33 dB, was -30 dB).

**Road sound:** the tyres' air cavity hums (about 230 Hz in the cabin), the road roars low through the body, and on a concrete road you hear each joint, front axle then rear.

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
