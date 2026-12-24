# How OSDS works: the deep dive in pictures

Ten pictures, each one layer deeper than [How OSDS works](technical-overview.md). For car people, sim racers and anyone who wants to read the code.

Every number names its source under the picture or in the picture's description. Numbers we worked out from the code are marked as worked examples; guesses are marked (estimate).

## 1. From an address to a road

Nine stages, each with its public data source. Amber times are measured.

![Nine stages run on your PC, each with its public data source. 1 Find the place: Photon place search, US results only, saved 7 days. 2 Roads, buildings and land use: OpenStreetMap through OpenFreeMap vector tiles. 3 Shape of the ground: USGS 3DEP bare earth at about 10 m. 4 Aerial photo: USDA NAIP, 2048 pixels a tile; 2.5 s from the fast server, about 20 s from the slow one (measured, note in the ground-skin code). 5 Building heights and use: Overture Maps and the USACE National Structure Inventory. 6 Trees: the WRI and Meta canopy height map. 7 AI sharpens the photo: Real-ESRGAN on the GPU, 1.4 s a photo with the GPU free, 2.9 to 5.0 s while the game draws at Ultra (measured on an RTX 2070 laptop, Unreal architecture notes). 8 Read the photo: the aerial eye sorts it into 12 kinds of surface, about 0.5 s a tile, and a colour match takes 2 ms. 9 Build meshes and collision on worker threads: the first 9 tiles are ready in 13 to 16 s (measured, same laptop). Stages with no time shown were not measured.](images/deep-dive/address-to-world.svg)

## 2. Tiles: near, far and saved

The car only ever needs a few hundred metres of full detail. The rest is a low landscape and a photo.

![Near the car the world is made of map tiles, one zoom-16 web map tile each: about 611 m across at the equator and 456 m in Wyoming. A 3 by 3 ring around the car is always built, two tiles at a time, and up to 3 tiles along the route are built ahead. How far ahead: speed times the larger of 5 s and twice the measured load time plus 4 s. Beyond the tiles a low landscape is drawn to 12 km, with photo layers at 13 km, 30 km at 10 m a pixel, and 90 km. On disk: a map cache of 5 GB by default (2, 5, 10 or 20), kept 30 days by default (7, 30, 90 days or forever); the least recently used files go first, photos before road and height data. While a place loads and nobody drives, the GPU runs Real-ESRGAN on the aerial photo in 128 pixel windows with 8 pixel overlap, turning 1024 pixels into 2048, about 0.9 to 1.4 s a photo on an RTX 2070 laptop; while driving it runs on the CPU so the frame keeps the GPU. Sources: OSDS tile manager, world streamer, regional terrain, saved places and neural detail code; times from the OSDS architecture notes.](images/deep-dive/tiles.svg)

## 3. A map line becomes a road

A centre line from the map is all the road code gets. Everything else is built from rules and real US sizes.

![Three steps, all sizes from the OSDS road code. 1, From above: the OpenStreetMap centre line is smoothed over 4 m, then given lanes by road class: 3.65 m on motorways, 3.5 m on main roads, 3.35 m on secondary roads, 3.2 m on others. Lane lines are 10 foot dashes every 40 feet (3.05 m in 12.2 m), 0.12 m wide; local streets get no paint. 2, The cut through a town street, height drawn 5 times taller: the road falls 2 percent from the middle (the crown), then a 0.45 m gutter that drops 3.5 cm, a 15 cm curb and a 1.8 m sidewalk that slopes 2 percent toward the road. On bends the road banks by 0.5 times speed squared over 127 times the radius, at most 6 percent. 3, A junction: the bigger road is laid first; the smaller one is cut into it in 0.5 m steps and blended back over 15 m. The stop line is 0.45 m deep and 5.25 m back. Roads more than 3 m apart in height cross on a bridge instead of joining.](images/deep-dive/road-and-junction.svg)

## 4. The place knowledge graph

Clues in, choices out. A fact on the map is never painted over by a guess.

![Clues go in on the left: map tags such as building use, year built and a mapped colour; the state and region; the measured climate class (Koppen); being near water; a clay tile roof seen in the aerial photo; the building's construction class from the USACE NSI; and, weakest, what a small local AI reads in nearby Wikipedia text. Each clue is a fact with a confidence from 0 to 1. 95 rules combine them, up to 6 passes. Choices come out on the right: wall material out of 7 (render, brick, siding, block, stone, concrete, metal), with shares counted from the EIA RECS 2020 and CBECS 2018 surveys; colour palette; details such as cornices and flat roofs; wear; street furniture colours. Examples from the rule file: dry climate gives a desert earth palette and flat roofs at 0.8; northeast and built before 1945 gives a cornice at 0.7 and red brick at 0.8; tropical and near water gives salt wear at 0.55; a clay tile roof makes stucco 2.5 times as likely and siding 0.4 times. A colour on the map is never painted over by a guess. Below: the Brush of God, coming in 4.3. Each tile is cut into 128 by 128 cells of about 4 m. Each cell rolls one die; nearly every cell stays clean. The odds rise with causes such as age, cracks, freezing and traffic, and each mark sits at its cause: a pothole in a cracked lane, a rust streak under a sill. Densities are estimates in the rule file, for example potholes 0.35 and oil drips 2.2 per 1000 square metres, streaks under sills 2.6 per 100 m of wall. The die is a hash of the world cell, so a place has the same marks on every visit.](images/deep-dive/place-graph.svg)

## 5. One frame on an RTX 2070 laptop

Two real tests. The top one is power-capped, so read its shares, not its total.

![Two measured tests, both parked on Ocean Drive, Miami Beach, 1920 by 1080. Top: one High-preset frame split by GPU pass (Unreal ProfileGPU, 3.0 build, 23 November 2026, GPU power-capped so the frame took 49 ms; read the shares). The rear-view mirror, a second camera view, 8.3 ms, lighting 7.5, post-processing and upscaling 6.5 (TSR 5.1 of it), Lumen bounce light 5.8, base pass 5.4 (Nanite 2.9), shadow maps 4.3, clouds 3.4, cloud shadows 2.9, everything else about 4.9. No single pass dominates. Bottom: speed test A, 20 December 2026, Ultra, GPU at about 90 W, one run in one place: average GPU time 32.4 ms as shipped (28 fps), 23.1 ms upscaling from 67 percent (40 fps), 26.3 ms with medium Lumen, 18.6 ms with both (46 fps), and 32.7 ms on the repeat. A 30 fps frame has 33.3 ms, a 60 fps frame 16.7 ms.](images/deep-dive/frame-budget.svg)

## 6. The physics step, 360 times a second

The curves are the real tyre of Danke, computed from its car file.

![Top: the order of work in one physics step of 1/360 s: pedals, steering, suspension load from 3 ground rays per wheel, load transfer through anti-roll bars, roll centres and anti-dive, gear choice, tyre side forces, stability control, then the drivetrain loop (traction control, engine and clutch, differential, brakes and ABS, tyre drive force), then all forces summed on the body, then water, drag and downforce, then tyre and brake heat. Left chart: side force of Danke rear tyre against slip angle, from the game's TMeasy tyre model and the car file. Parked load 4665 N: peak 5570 N at 8.9 degrees. In a 1 g corner, the outside tyre carries about 7420 N and peaks at 8290 N at 10.4 degrees; the inside tyre carries about 1910 N and peaks at 2430 N at 7.4 degrees. The two corner loads are an estimate from a simple even split of the 2760 N transfer. Together the pair gives 10,700 N, 4 percent less than 2 times 5570: weight transfer costs grip. Right chart: drive and brake force against slip ratio at the parked load: peak 5780 N at 13.9 percent slip, sliding 4530 N past 67 percent.](images/deep-dive/physics-step.svg)

## 7. Game against the real road test

Every car is driven on a test bench and compared with a published road test.

![For each car and test, a dot shows the game's result minus the real car's published test result. The shaded band is the pass band: 0.15 s for 0 to 60 mph, 5 ft for 70 to 0 mph braking, 0.02 g on the skidpad. Hollow dots have an estimated or stand-in target. Three launches are open items, drawn as arrows past the edge: Mid-Engine V8, Family Minivan and Eighties V8 Coupe, where the real test used launch control, rollout or a fed-in throttle and the game bench floors the pedal from rest. Danke: 0 to 60 mph game 3.13 against real 3.0; 70 to 0 mph game 134.1 against real 136; Skidpad game 1.065 against real 1.06. Biggie: 0 to 60 mph game 6.74 against real 6.6; 70 to 0 mph game 176.7 against real 172; Skidpad game 0.901 against real 0.91. 1999 Roadster: 0 to 60 mph game 7.99 against real 7.97; 70 to 0 mph game 172.9 against real 173; Skidpad game 0.884 against real 0.89. 2001 Roadster: 0 to 60 mph game 7.75 against real 7.8; 70 to 0 mph game 172.9 against real 173 (estimated or stand-in target); Skidpad game 0.875 against real 0.89 (estimated or stand-in target). Mid-Engine V8: 0 to 60 mph game 3.55 against real 2.8; 70 to 0 mph game 152.0 against real 148; Skidpad game 1.025 against real 1.03. Electric Sedan: 0 to 60 mph game 5.34 against real 5.4; 70 to 0 mph game 165.6 against real 165 (estimated or stand-in target); Skidpad game 0.896 against real 0.88. Family Minivan: 0 to 60 mph game 8.24 against real 6.7; 70 to 0 mph game 183.5 against real 180; Skidpad game 0.75 against real 0.74. Eighties V8 Coupe: 0 to 60 mph game 8.61 against real 6.8; 70 to 0 mph game 202.6 against real 208 (estimated or stand-in target); Skidpad game 0.867 against real 0.85. Sixties Convertible: 0 to 60 mph game 9.0 against real 8.9; 70 to 0 mph game 259.3 against real 264 (estimated or stand-in target); Skidpad game 0.699 against real 0.7 (estimated or stand-in target). Real numbers: mostly Car and Driver instrumented tests; Road and Track for the Eighties V8 Coupe; Car Life for the Sixties Convertible; Consumer Guide for the 2001 Roadster's 0 to 60.](images/deep-dive/car-accuracy.svg)

## 8. Sound made by math

The pitches are worked from the code's formulas, not measured from recordings.

![These sounds are computed, not played back: 22,050 or 44,100 values a second. Top: the engine path. Each cylinder fires a pressure pulse at its own crank angle (exhaust valve opens 130 degrees after firing), the pulse runs through the header (smoothed above 4 kHz), the pipe (2.2 kHz) and the tailpipe (1.6 kHz), then the muffler, then either the air outside or the cabin. Middle: where each sound sits in pitch, worked from the code's formulas for a four-cylinder engine at 3000 rpm and Danke's tyre at 56 mph (25 m/s): road roar through the body around 85 Hz, engine firing 100 Hz, muffler body 180 Hz, tyre cavity hum about 190 Hz, tread hiss around 525 Hz, wind below about 500 Hz, engine harmonics up to 1600 Hz, rasp 1900 Hz. Inside the cabin a 2400 Hz low-pass filter softens everything above. Bottom: a car passing at 30 m/s (67 mph), 5 m away: its pitch rises 1.6 semitones as it comes, then falls 1.4 semitones as it goes (Doppler, speed of sound 343 m/s). It is heard from 90 m and full volume within 3 m; at most 4 passing cars are voiced at once.](images/deep-dive/sound.svg)

## 9. Light, checked against real photos

The sky sets the exposure; licensed street photographs score the result.

![Top chart: the exposure the game's camera aims for as the sun climbs, worked from the OSDS daylight model: sky light from the IES clear and overcast sky formulas, a grey card (18 percent) under it, then EV = log2 of luminance times 100 over 12.5. Clear sky with the sun at 60 degrees: about EV 15.5; overcast: about EV 13.0; at sunset about EV 8.5 and the display curve lifts night scenes (below EV 10 it keeps 55 percent of each step) so you can still see. The camera meters only within a band around this target, 1.9 stops wide by day. Bottom: the realism score. The game renders the exact spot of a licensed street photograph and a script compares the two pictures in six parts: layout 25, structure 25, tone 15, detail 15, colour 10, sky 10 points. 3.0 baseline, 22 November 2026, Ultra, 16 photographs: mean 40.0 out of 100, highest 55.0 (plains), lowest 29.2 (Anchorage). Example of the score deciding: a narrower 1.5 stop exposure band dropped the Tail of the Dragon from 45.8 to 37.3.](images/deep-dive/light.svg)

## 10. Race AI and traffic

Rivals share one racing line. Town cars follow the car ahead and wait their turn.

![Top, a corner seen from above: the racing line runs wide, clips the inside, and runs wide again. It is found in 2000 rounds: first the shortest path, then from round 300 the smoothest curve, kept 1.4 m inside the track edge. Then a speed plan: the fastest each bend allows from tyre grip and banking, a forward pass for engine power, drag and slope, and a backward pass for the brakes, all inside the friction circle; rain cuts grip. Rivals: all follow that line. Five skill levels, Rookie to Ace, use 74 to 94 percent of the grip and 68 to 93 percent of the brakes. They steer by looking 5 m plus half their speed ahead, 7 to 35 m. They keep 6 m plus 0.6 s behind a car, 3 m plus 0.08 s in a tow. To pass: a slower car within 25 m, move 2.8 m to the side (the current side first), only if that lane is clear, 2.7 m centre to centre, never faster than 1.5 m a second sideways. Track limits: 8 m gained per cut, 3 warnings, then 5 s penalties. Traffic: each car follows the car ahead with the Intelligent Driver Model: comfortable acceleration 1.4 m/s2, braking 2.0, a 2 m gap when stopped, 1.4 s time gap. A red light or a stop sign acts like a stopped car at the stop line; at yellow a car within 25 m goes on. Left turns wait for a 4.5 s gap, accepting 2.5 then 1.5 s as the wait grows. Lane change when a car ahead within 35 m is slower: one lane, over 3 s and at least 25 m, then 6 s before the next.](images/deep-dive/race-ai-traffic.svg)

## Where the numbers come from

| Picture | Source |
|---|---|
| 1, 2 | OSDS map helper and streamer code; times measured on an RTX 2070 laptop (OSDS architecture notes) |
| 3 | OSDS road network and tile builder code |
| 4 | Place graph code and its rule file; wall mix (EIA RECS 2020, CBECS 2018); Brush of God: 4.3 work branch, not released, densities are estimates |
| 5 | ProfileGPU capture, 3.0 build, 23 Nov 2026 (power-capped); speed test A, 20 Dec 2026 (full power, one run, one place) |
| 6 | TMeasy tyre code (after G. Rill) with `porsche992.json`; corner loads are an estimate |
| 7 | Car bench results and published tests in the [car reference](reference/cars.md) |
| 8 | OSDS audio code; pitches are worked examples |
| 9 | Daylight model and camera code; realism score lab and its 3.0 baseline |
| 10 | Racing line, race driver, race rules, traffic and signals code |

The full text version, part by part: [technical deep dive](technical-deep-dive.md).
