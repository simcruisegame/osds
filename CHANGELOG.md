# Changelog

The short version of each release, newest first. Every release has full notes in [docs/release/notes/](docs/release/notes/). OSDS was called SimCruise up to 2.0.3 and Sunday Driver up to 1.0.8 ([history](docs/history.md)).

## Unreleased

- Tests: `OSDS.World.TerrainNeverOverRoad` is skipped with a message when no places are recorded (every fresh worktree), instead of failing; with recordings it gates as before.
**No long frame when the far landscape arrives:** the far landscape's photographs are prepared on a background thread. Before, one frame of about 110 ms came a few seconds into a drive.

- Race tracks have a start box: a painted bay with a chequered band, 60 m behind the start/finish line (estimate: behind a grid of six cars), with a marker over it that shows the distance. Stop in it and the track menu opens: a hot lap against the ghost of your best lap, or a race with the number of cars (1 to 11), the drivers' level and the laps you choose. At a track the speed card now always shows the g-force meter, and the tyre card always shows the brake temperatures.
- The parked CR-V no longer shows its name or emblems: the lettering on the tailgate (chrome letters, the small blue letters under them and the flat lettering front and rear) and the front grille emblem are removed from the model, with a test.
- Player cars: add your own car as a folder in `Saved/PlayerCars` (a Car file, a presentation file and a glTF model). The game checks it first and refuses anything that is not data or that points out of the folder. Models in `.glb` files now show their textures too. See [Player cars](docs/unreal-building.md#player-cars).
- The menu says when a newer version is out: "Version 3.1.0 is available (you have 3.0.0)" under the place name. The game asks once per launch with one request to the project's public releases page and sends nothing about the player or the PC; with no network it shows nothing. `-OsdsNoUpdateCheck` turns it off.
- Daylight is warmer and less washed out: in a high sun the camera keeps some of the sunlight's warmth (white balance up to 6500 K instead of 6000 K; asphalt is now neutral grey instead of blue-grey), the white glow round a low sun is smaller (aerosol forward scattering 0.7 instead of 0.76), and places whose climate has no fitted colour look get a mild default one (saturation 1.10, contrast 1.045) instead of the flat neutral. No GPU cost.
- Daylight looks less pale and hazy: the sky is blue again (the low sea-level haze is thinner, a 0.45 km scale height instead of 0.7), sunlit walls and roads keep their brightness instead of being squashed toward grey (highlight contrast 0.8, shadow contrast 0.7), and exposure is 0.15 stop brighter. Over six real-photo comparisons the realism score rose from 46.1 to about 48. Nothing new is drawn, so the frame costs no more GPU time.
- Wild grass has its season. Unmapped open land outside towns and deserts is grass now, not bare soil lit to the aerial photo's brightness: green where the season is green, cured straw where it is dry. California's wild grass stays gold from June until the rains green it (by January), so Laguna Seca in November has tan-gold hills instead of near-white ground (base colour about 0.24/0.21/0.15 against 0.29/0.29/0.25 before). Built-up tiles keep their lots and sidewalks. Cost: about 0.5 ms more GPU time at Laguna (the grass field now runs on those hills), none on Ocean Drive.
- `osds.Look.IdView 1` paints every surface by what it is (grass, cured grass, soil, sand, paving, water, asphalt, paint, buildings, props) and stamps cars, trees and barriers in the custom stencil, so offline tools know what they may repaint. Cars are never repainted. `osds.Look.Bake <dir>` lays an offline-baked ground texture over the ground as a decal (prototype).
- A colour look per climate (data/look/looks.json), fitted from licensed photographs of places in the same climate class and folded into the tone-mapping table the engine already builds (no per-pixel cost). Only classes with at least two photographs get one; so far that is the humid continental class (Chicago, Detroit, Nebraska, the plains), and everywhere else stays neutral. `osds.Look.Grade 0` turns it off.
- The 2001 Miata is now a turbo build: about 300 hp at 20 psi (estimates for a typical NB 1.8 turbo street build), boost that builds from 2500 rpm with a short lag and vents when you lift, 225/45R15 tyres on 15x9 wheels, a rear wing with real downforce, and a boost gauge under the rev bar (psi on boost, inHg of vacuum off it). Skidpad 0.99 g; 0-60 mph is traction-limited at about 6 s on the bench.
- Roads meet the ground: the edge of a road with no kerb, and of a race track, now slopes down onto the ground instead of standing on a hidden wall that showed as a 10-70 cm step beside the road. A race track has level run-off beside it, not a roadside ditch. A new check counts such steps (34909 on the Miami test tiles before, 497 after, almost all where two roads meet).
- Race-track kerbs are raised now: a 35 mm ramp up to the track edge that the wheels ride over (estimate; FIA kerbs stand at most 50 mm). Grass and dirt off the road grip less (about 0.65 of dry asphalt, a third less when wet; estimates from skid tests on grass and Wong's earth-road figure), so running wide at a track costs time.
- Tests: the car drives the same at 15, 30, 50 and 144 frames per second (the physics runs on its own fixed 1/360 s step; a slow frame drops no physics step; controls sent once a frame land at most one frame late: 0.4 m after a 6 s drive at 15 fps). `OsdsPerf.csv` has two more columns, the longest frame and the frames over 50 ms (hitches); an older file is kept as `OsdsPerf-old.csv`.
- Water that is dry most of the year (seasonal ponds, basins, playas, washes) or runs in a culvert is no longer drawn as water; the map's tags are kept and each water area has a reason code (`-OsdsScanView` draws them), and ponds and lakes are a dark olive, not bright teal.
- Turn helpers at the race tracks (Settings, Track helpers; off by default): a card for the next corner with an arrow, the speed to carry and the distance to the brake point, and a racing line on the road that turns amber where you should ease off and red where you must brake. The line now shows on the road (its strip faced down before, so the game did not draw it) and stays in place when the world re-centres on a long lap. The line and its speeds are worked out for the car you drive (its grip, power, drag and brakes) on the track's real course from OpenStreetMap.
- Races at the tracks (Drive, Race): up to 11 cars the same as yours, on the same physics, driven by Rookie to Ace drivers who follow the racing line through the pedals and the wheel, brake for each corner, keep a gap and pass a slower car where there is room. A grid behind the line, five red lights, your place, lap and gaps on the HUD, and the result at the flag. The drivers brake inside the friction circle, brake earlier downhill, and catch a slide.
- In a race, the gap to the car ahead and behind is now time on the clock (how long since that car was where you are), as a pit board shows it. It was the distance over your own speed, which read half a minute while you were slow.
- From the driver's seat the tyre card sits at the bottom right and the race card beside the lap card, both clear of the rear-view mirror.
- No more stall when new ground arrives in a forest: the trees were all planted and drawn again in one frame (62 to 70 ms for 10,000 trees, measured on Tail of the Dragon). Each tile's trees are now planted once and drawn over six frames; the worst frame there went from 102 ms to 38 ms.

- A light squeeze of the trigger now pulls the car away, as a light pedal does in a real car (the Miata stayed still at half trigger in 3.0.0). The engine's throttle plate is modelled again, and traction control cuts torque, not air.
- Lap times at the race tracks: cross the start/finish line and the clock runs (LAP, LAST, BEST at the top right). A lap counts only if it stays on the track, takes no short cut, is not reset and does not go the wrong way; the card says why when one does not.
- Lap timer, part 2: three sectors per track (purple for your fastest, green faster than your best lap, amber slower), a live delta to your best lap at the same point of the track, and each car's best lap at each track kept between sessions (Saved/OSDS/laps.json). Race tracks has a new Best laps list; choose a lap to start at that track. The clock keeps running with the HUD hidden, and at a shared start line (the Charlotte Roval, the Indianapolis road course) it times the track you chose.
- A ghost of your best lap: at a track where this car has a best lap, a see-through copy of it drives that lap with you, leaning with the banking (osds.Lap.Ghost 0 hides it).
- Tyre pressure matters more truly: an under-inflated tyre runs hotter (18 psi in a 26 psi tyre: about 3 K hotter after ten minutes on a track), and its grip gain stops at about 20 % under the placard (+2 % at 18 psi, not +8 %). Rain cools the tread. Each car has its own best tyre temperature (street tyres 70 C, the Porsche's and the Corvette's 80 C), and the HUD colours each tyre by the grip it gives: blue cold, white working, amber and red hot.
- Sebring: the lap no longer ends at Collier Curve (the road joined an unnamed service road there), and the old runway concrete counts as track.
- Houses: fascia boards and gutters on the eaves, downspouts, brick chimneys (more in the cold north), a concrete driveway and a curbside mailbox at homes with a front yard, and a darker weathered band up each outside corner.
- Tyres and brakes heat up and cool down: four temperatures per wheel (tread, carcass, the air inside, the brake disc). Cold tyres grip a few % less and hot ones fade; pressure rises as they warm; a disc past about 450 C fades the brakes. At a track the HUD shows each tyre's temperature and pressure (osds.Hud.Tyres 1 shows it everywhere).
- The Corvette's tyre pressure is the door placard's 30 psi.
- Building corners are no longer ruled lines: stucco and concrete corners are rounded (a 19 mm bead, as real ones are formed), brick and siding a few mm; their paint chips and their foot is grimy, inside corners hold dirt, and walls stand on a plinth (a concrete foundation or a darker painted base, 0.2-0.5 m). `-OsdsNoBuildingEdges` shows the walls as before.

- Street furniture as real models: fire hydrants (in their mapped colour), benches, litter bins, steel bollards and utility cabinets from CARLA's open assets, and our own curbside mailbox with each house's box and post colours, in place of the plain boxes. Bollards are a US 6 in steel pipe standing 3 ft above the ground (City of Raleigh standard detail GW-10.06). Utility cabinets mapped in OpenStreetMap appear for the first time. Furniture behind a narrow sidewalk now stands on the ground as drawn (a cabinet on a lawn floated at the sidewalk's height). About +0.1 to +0.5 ms GPU at close views (this laptop, Ultra).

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
