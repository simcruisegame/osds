# Changelog

The short version of each release, newest first. Every release has full notes in [docs/release/notes/](docs/release/notes/). OSDS was called SimCruise up to 2.0.3 and Sunday Driver up to 1.0.8 ([history](docs/history.md)).

## 4.5.1 (2026-12-24)

**Clear race tracks, and a manual car that starts in gear.**

- **Race tracks:** stray pieces of wall are gone from the racing surface at nine ovals. Walls, guard rails, poles and trees now share one check that keeps them off the track.
- **Manual gearbox:** a rolling start or a reset on the move puts the car in the right gear, not in neutral.
- **Menus:** the race season is in the pause menu. Gearbox has three clear choices: Automatic, Manual, and Manual with clutch. Ask for a race on a street, and the race menu takes you to a track.
- **Our own names** for every race and series, such as the Flapjack 200 and the Gravy Cup. Tracks are named after their towns. Your laps, seasons and logbook move over.
- **On screen:** Hawaiian names show the ʻokina, long messages stay clear of the race card, and a penalty shows its half seconds.

**Known issues** — Tested less than usual: the automatic tests and a full race were not run on this build.

[Full notes](docs/release/notes/4.5.1.md)

## 4.5.0 (2026-12-24)

**Ten cars of our own, and drifts you can hold.**

- **Our own cars:** Green Bean, Biggie, Danke, Otto, Racecar, Lefty, E2 and All-Nighter replace older models. Forge Stallion, an electric crossover, and Slide Dish, a drift car, are new. All have full interiors and live speed readouts, and no badges.
- **Driving:** hold a drift with keys or a controller, and launch from neutral with the revs up. Puddles pull at the wheels.
- **Choosing a car:** pick from a list, and keep driving while the car loads.
- **World:** streets the game has built are saved on your PC. Animals hear a loud car sooner.
- **Racing:** every rival has its own paint and number. Other drivers slow down more in the wet, and race cars brake more steadily.

**Known issues** — Tested less than usual: the last changes were built but not played yet, and there was no full test run or speed table.

[Full notes](docs/release/notes/4.5.0.md)

## 4.4.0 (2026-12-23)

**Our own first car, water you can see into, and a country that moves.**

- **Carbon Coupe:** the first car we build ourselves, with a full interior.
- **Water and weather:** real water with waves and foam, rain and wipers on the windshield, haze and mist, and mirrors that match a grey day.
- **Your time of day:** a drive starts at the time on your PC, in today's season. Settings has any other hour.
- **Life beside the road:** trees that keep their shape and move in the wind, cows and dogs that see your car, fenced yards, and 40 nature sounds made from US National Park Service recordings.
- **Roads and buildings:** bridges that go over, raised medians, changes for fewer steps in the ground, and windows with depth.
- **Racing:** choose the laps in every race, seasons with a points table, races that run to the end, steadier rivals and floodlit night ovals.
- **Starting and updating:** a new loading screen, the road ahead first, and updates from the game's own menu.
- **Your car:** tall vehicles you add stand on their wheels, with thanks to the player who reported it. More USB wheels, pedals and shifters.

**Known issues** — 4.4 was tested less than usual, and we have no full speed table for it. The picture can still freeze for a moment, up to 2.5 seconds in our last test drives. People on the sidewalks are off by default.

On 4.3 or older? Download 4.4 by hand once. From 4.4 on, the game can update itself.

[Full notes](docs/release/notes/4.4.0.md)

## 4.3.0 (2026-12-22)

**One clean road surface, rivals that race you, and busier streets.**

- **Roads and tracks:** roads, pit lanes and tracks join into one surface. Start lines corrected at nine ovals, mapped stands, more surface types, wet grip and track rubber.
- **Ten-minute race:** one choice on the start screen puts you among 12 stock cars for 32 laps at Bristol, Tennessee.
- **Track names:** every one of the 36 tracks is now called by its city and state. The search box still finds a track by its old name.
- **Racing:** rivals that plan with their own car and pass at any speed, race lengths, stages, overtime, cautions and safety cars, and a reset that waits for a gap.
- **Best times:** the four famous roads have a clock and a ghost. Best laps belong to the car physics they were driven on; older ones stay, marked older.
- **Streets:** racks, bins, benches and bus stops on the sidewalks, far fewer toy houses downtown, and brick walls in brick colours. Nobody parks along a median any more, and wheel tracks no longer shine like paint.
- **Sharper ground** from free state, county and city photos, where there are some.
- **Sound:** new tyre sounds, birds by day and crickets on warm nights, all made by code.
- **Look and speed:** wear on roads and walls, softer thin fences, a lighter Ultra, and AMD FSR as a choice of upscaler. Frame generation is there too, off by default.
- **Menus:** see and change every button in Settings, with a card on your first drive, a Credits and legal page, short race messages that take turns, and hints for the device you use.

**Known issues** — The picture can freeze for a moment when a drive starts. Steps are left in the road surface of some ovals.

From 4.3 on there is one release each quarter. Every pull request that benefits everyone is welcome.

[Full notes](docs/release/notes/4.3.0.md)

## 4.2.0 (2026-12-19)

**Places you can recognize, racing worth a second lap, and a cockpit for a menu.**

- A newer stock car with five gears, and drafting behind other cars.
- The game remembers the ground around you, so grass no longer pops up on lap 2.
- Gas stations with names, rooms behind windows, and things on porches and in yards that fit the place.
- Real wear on walls, roads and open ground, and walls that shine as the real ones do.
- Traffic that gives way, with an Off, Reduced or Full setting, and a natural head movement in the driver's seat.
- Houses with real window frames and porches, out of the lane, and signs that stand on the ground.
- Water with weight: soaked roads take more grip at speed, and lakes stop the car. Cars don't swim.
- An intro film made in the game, a new animated main menu, and carbon and brushed aluminum on every gauge.
- A loading bar, a choice of how long places stay on your PC, and far fewer downloads.

**Known issue** — A short freeze can happen the first time you enter a new area.

[Full notes](docs/release/notes/4.2.0.md)

## 4.1.0 (2026-12-17)

**Bring your own car, and a world that takes light like the real one.**

- Add your own car: pick a 3D model in the menu and drive it. No code, no files to edit.
- Every surface takes light its own way: dull dirt, worn tyre tracks, wet ground in the rain.
- Grass, weeds and flowers from scans of real plants, growing in patches.
- Sharper photos on distant terrain and a 2 GiB map cache that prioritizes roads and elevation.
- Better trees: full crowns, branches and trunks.
- Low sun bleaches the road less, and you can make out the cabin at night.
- Revised cockpits for all five race cars and a fix for false downshifts in handbrake turns.
- Body roll tuned on the Mini and Porsche, and the Mini brakes a spinning front wheel.

**Known issue** — The turbo Miata exceeded the rear slip target in a full-lock launch on the test pad.

[Full notes](docs/release/notes/4.1.0.md)

## 4.0.0 (2026-12-15)

**Real roads with wear, race cars with colour, and a reason to drive.**

- Road Memory: real US government records paint each road's age, cracks and traffic wear.
- Sharper ground: the government's source photos at about 0.25 m a pixel, with scanned grass, soil and gravel close up.
- Skid marks, haulers, hay bales, boulders and other roadside things, each where it belongs.
- A photographic film curve with open shade, and new leaves and needles on the trees.
- A richer world: streaked walls, tyre marks, power lines, rooftop gear, street art, real grass blades, better roofs, signs and street lights.
- Green grass, rock, gravel and desert from 15 new land scans.
- A Season setting. The world starts in summer.
- Road dirt, chips and rust on cars and street props.
- Race tracks come alive: grandstands with crowds, floodlight masts, rubber on the racing line, worn paint.
- Five race cars in many colours and numbers: stock car, open-wheel car, Le Mans prototype, GT1 and formula car.
- A real V8 sound for the stock car, new voices for every race car, and rivals you can hear.
- Real race rules: pace car and rolling start on ovals, cautions, flags, track limits and penalties.
- Start screen, road trips, lap medals and a logbook.
- Race tracks load fully before you start, and no grid slot sits in a wall.
- Fewer stalls in forests. Hold R (or View) to restart.
- Gone for now: the Corvette C8, Ford Raptor and Jeep Grand Cherokee. Their models came from other games.

[Full notes](docs/release/notes/4.0.0.md)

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
