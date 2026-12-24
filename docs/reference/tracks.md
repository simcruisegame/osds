# Race tracks

All the details. The short page with pictures: [tracks.md](../tracks.md).

The pause menu's **Race tracks** row lists 22 oval tracks and 14 road courses (among them the ones inside the ovals of Concord, North Carolina and Speedway, Indiana, and the streets of Long Beach, California) across the US. Choose one and the car starts on its start/finish straight, facing the way the races run. Mapped parking areas can have parked cars. The track is free of public traffic. You can race up to 11 AI cars, set a lap time with sectors and chase your best-lap ghost.

OSDS is not affiliated with or endorsed by any track or racing series. A track is called by its city and state, and nothing else (two tracks in one place have "(oval)" and "(road course)" after it). The search box still knows the old names (`never_shown_names` and `never_shown_search` in `data/tracks/tracks.json`), but no screen shows them. There are no track or series logos, no sponsor names and no lettering in the world.

## How a track is built

Everything that says where a track is comes from OpenStreetMap, live, like every road in the game:

- **The racing surface** is the map's `highway=raceway` ways (the vector tiles' class `raceway`), drawn as road ribbons on the elevation like any road (`helper/road-widths.mjs`, `helper/road-grade.mjs`, `FOsdsRoadNetwork`). One-way ways give the racing direction.
- **Width.** OpenStreetMap rarely maps a raceway's width and the vector tiles drop it, so each track has a typical width by kind (Daytona Beach, Florida at 12.19 m and Lincoln, Alabama at 14.63 m have their published racing widths): other long ovals 18 m, intermediate ovals 16 m, short ovals 15 m, road courses 13 m; pit lanes are at most 12 m. These are estimates, not measurements.
- **Banking.** An oval's figures for its turns, frontstretch and backstretch follow the loop and ease between them as the track curves. Tracks with published progressive banking, including Bristol, Tennessee, can rise more steeply in the upper lanes. The sources and measured profiles are in `data/tracks/tracks.json`. Because the height depends on position, both Tiles at a Seam use the same banking. Road courses that leave the oval ease off its surface over 45 m (estimate).
- **The loop and the start** are made once by `scripts/tracks/curate.py` from the OpenStreetMap ways: the loop is the outer boundary of the oval's raceway lines (its infield road course, pit lane, kart and dirt tracks left out by name); the start is the point of the loop nearest the middle of the pit lane, which is the start/finish straight at nearly every US circuit. Ovals run counter-clockwise; road courses run the way their mapped one-way ways run (Monterey, California, Austin, Texas and the road course of Concord, North Carolina counter-clockwise, the others clockwise). The mapped loop length is checked against the published length (`OSDS.World.Tracks.Data`).
- **One racing surface per banked oval.** The oval's ribbons and shared road-course ribbons use the same height model in every Tile (`OsdsTracks::SurfaceAt`). It uses the centre height round the lap and the banking out from the loop line. The centre heights are fitted from the ground (USGS 3DEP where the map helper has it) and bundled in `data/tracks/surfaces.json`.
- **The apron and the pit lane beside a banked oval** take the surface too: past the bottom edge it holds level (the edge's height) for 15 m, and the ground there (`OsdsTracks::ApronAt`) sits 1 cm under it, so a pit or apron ribbon and the racing ribbon meet with no dip or step between them. `OSDS.Network.Tracks.AcrossSteps` samples across the track from the infield to the wall and fails on a step over 2 cm on the racing surface (10 cm on the apron).
- **Road-course camber from lidar.** A road course's `cross_profile` (the right side's rise in degrees every 10 m round the lap) is measured from USGS 3DEP lidar: `scripts/tracks/bank_survey.py [ids]` samples the ground across the line into `Saved/BankSurvey/<id>.csv`, `scripts/tracks/bank_profile.py` writes the profiles into `tracks.json` (curation keeps them while a course does not move), and `bank_compare.py <logs>` tabulates lidar, published and built banking (`OSDS.Network.Tracks.BuiltBank` prints the built figures). The road courses of Concord, North Carolina and Speedway, Indiana take the oval's figures where they run on it.
- **Lines, walls and fences** (`OsdsTrackDetail`): white edge lines; on an oval the line at the bottom of the banking, double yellow at Daytona Beach, Florida and Lincoln, Alabama (`out_of_bounds_line` "yellow" in `data/tracks/tracks.json`), white at Hampton, Georgia, which has the same out-of-bounds rule, and white elsewhere (estimate); a white start/finish line at the start point; on every oval stretch, the outside wall with a SAFER barrier face, concrete behind it and a 6.7 m catch fence of posts and cables on top; a pit wall between the pit road and the frontstretch. Road courses get red and white kerbs on the inside of every corner tighter than 140 m radius. Walls and fence posts collide.
- **Track materials.** The racing surface can be asphalt, concrete or a mix. Turn on `osds.Track.RubberLook` to see the rubber laid down along the racing line.

## Using it

- Pad: Menu, then **Race tracks** (the flag), then **Oval tracks** or **Road courses**, then the track. B goes back.
- Best laps are kept on this PC in `laps.json`, each with the version of the car physics it was driven on (`OsdsCarPhysics::Version` in `Source/OSDS/Public/Vehicle/OsdsPhysicsVersion.h`, raised by hand when a change moves lap times by more than 0.5 % (estimate)). Laps from another version, or from a file made before laps carried one, stay in **Best laps** marked older: they give no ghost, no medal and no gap. A lap with any part of it in a race never becomes a best lap.
- Command line: `-OsdsTrack=<id>` starts at a track (`-OsdsTrack=daytona`); the ids are in `data/tracks/tracks.json`.
- Tests: `OSDS.World.Tracks.Data`, `OSDS.World.Tracks.Banking` (offline) and `OSDS.Network.Tracks.StartResolves` (needs the map helper and the network: every track's start resolves to its racing surface, within 60 m of the line, facing the racing direction).

## Track cards

`data/tracks/cards/<id>.json` is the Track card of each track: what open data knows about it, for the builders to read. The game builds from its mapped outlines and lines (`Source/OSDS/Private/World/OsdsTrackVenue.cpp`): grandstands, garages, walls, fences, gravel, lawns, parking and camping. Where a card maps nothing, a rule stands in; the rules and every size they use are estimates and say so in the code. The switches are in [unreal-building.md](../unreal-building.md) (`osds.Track.*`). Each fact has a source and says how it is known:

Street furniture placement skips racing and pit ribbons. Mapped stands can have portable toilets on the spectator side, and mapped camping areas can have tables, chairs and toilets. Each prop needs clear ground away from the racing surface. A pit ribbon ending on a Tile is insufficient evidence for a crash cushion. Crowd barriers need a mapped queue or gate before they can be placed.

| `know` | Meaning |
|---|---|
| `measured` | read from a survey (USGS 3DEP ground) |
| `published` | a figure in print |
| `mapped` | a tag in OpenStreetMap says so |
| `inferred` | a rule in `card.py` says so, from mapped things (estimate) |
| `missing` | open data has nothing. The real track may still have it |

`uv run --no-project --with shapely python scripts/tracks/card.py <cache dir> [id ...]` makes them (one request per track, cached), and `--at lat,lon --out card.json` makes one for any raceway. `scripts/tracks/draw.py` draws a card from above. `scripts/tracks/test_tracks.py` checks the data offline.

How many of the 36 tracks have each fact:

| Fact | Any source | Measured | Mapped | Published | Inferred | Missing |
|---|---|---|---|---|---|---|
| course | 35 | 0 | 35 | 0 | 0 | 1 |
| direction | 35 | 0 | 35 | 0 | 0 | 1 |
| layouts | 30 | 0 | 30 | 0 | 0 | 6 |
| pit lane | 34 | 0 | 34 | 0 | 0 | 2 |
| surface | 25 | 0 | 24 | 1 | 0 | 11 |
| surface change | 0 | 0 | 0 | 0 | 0 | 36 |
| width | 35 | 0 | 4 | 2 | 29 | 1 |
| track area | 3 | 0 | 3 | 0 | 0 | 33 |
| kerbs | 9 | 0 | 9 | 0 | 0 | 27 |
| banking | 24 | 1 | 0 | 23 | 0 | 12 |
| pit stalls | 3 | 0 | 3 | 0 | 0 | 33 |
| grandstands | 31 | 0 | 31 | 0 | 0 | 5 |
| buildings | 36 | 0 | 36 | 0 | 0 | 0 |
| building use | 34 | 0 | 34 | 0 | 0 | 2 |
| gravel | 9 | 0 | 0 | 0 | 9 | 27 |
| paved runoff | 2 | 0 | 0 | 0 | 2 | 34 |
| grass | 26 | 0 | 26 | 0 | 0 | 10 |
| woods | 25 | 0 | 25 | 0 | 0 | 11 |
| barriers | 26 | 0 | 26 | 0 | 0 | 10 |
| fences | 28 | 0 | 28 | 0 | 0 | 8 |
| parking | 35 | 0 | 35 | 0 | 0 | 1 |
| camping | 19 | 0 | 19 | 0 | 0 | 17 |
| light towers | 1 | 0 | 1 | 0 | 0 | 35 |
| street lamps | 7 | 0 | 7 | 0 | 0 | 29 |
| tunnels | 30 | 0 | 30 | 0 | 0 | 6 |
| bridges | 19 | 0 | 19 | 0 | 0 | 17 |
| water | 33 | 0 | 33 | 0 | 0 | 3 |
| paddock roads | 34 | 0 | 34 | 0 | 0 | 2 |

A mapped wall or fence runs beside at least 80 % of the course at 17 of 36. Light towers, surface changes and run-off are almost never mapped: builders need a rule for them. Raceway outlines (`track area`) and width tags give a true width at a few tracks only.

## Updating the list

`uv run --no-project --with shapely python scripts/tracks/curate.py <cache dir>` fetches each track's raceway ways from Overpass (once, cached) and writes `data/tracks/tracks.json`. Places, lengths and banking are the curated part at the top of the script; change them there, with the source.

Three road courses are not the outer boundary of their raceway lines, so `ROUTES` in that script names the points the lap passes and routes it along the mapped ways, never against a one-way and never across a gap: the road courses of Concord, North Carolina and Speedway, Indiana, and the full course of Sonoma, California. `--courses` writes only these into the file there is. An oval's start/finish line is beside the middle of its mapped pit lane unless `OVAL_STARTS` names the point, with its source or "estimate". A pit lane mapped as a ring round the whole lap is no guide and is skipped. `line_fault` stops the script when a line lies in a turn, or in any bend on an oval whose front is straight at the line; `scripts/tracks/test_tracks.py` runs the same check on the file there is. Where the line is not in the middle of the straight with `bank_front_deg` (Lincoln, Alabama, Avondale, Arizona and Newton, Iowa), `bank_at` names that middle, so moving a line never moves the banking. After a banked track's start moves, `scripts/tracks/surface_key.py --rekey <id>` renews its key in `surfaces.json` (only where the front and back straights have the same banking; otherwise give it a `bank_at`, or bake again).

## Licences

- Track geometry: © OpenStreetMap contributors, ODbL 1.0. The start points, bearings and loops in `data/tracks/tracks.json` are derived from OpenStreetMap and are under the ODbL.
- Lengths and banking: published facts, cited per track below (Wikipedia, CC BY-SA, facts only).
- No Google data, no track logos, no sponsor names and no venue names: every track is listed by its city and state.

<!-- The tables below are written by scripts/tracks/docs.py from data/tracks/tracks.json. -->

## Oval tracks (22)

| Track | Id | Start (lat, lon) | Facing | Length mi (published) | Loop mi (map) | Width m | Banking used | Notes | Sources |
|---|---|---|---|---|---|---|---|---|---|
| Daytona Beach, Florida | `daytona` | 29.18787, -81.07263 | 218° | 2.5 | 2.489 | 12.19 | 31° turns, 18° front, 3° back | Turns 31°, tri-oval 18°, back straightaway 3° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The track operator's published specification · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Lincoln, Alabama | `talladega` | 33.56310, -86.06910 | 144° | 2.66 | 2.667 | 14.63 | 33° turns, 16.5° front, 2° back | Turns 33°, tri-oval 16.5°, straights 2° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The track operator's published specification · A published track profile of this oval (2022) · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Richmond, Virginia | `richmond` | 37.59113, -77.41928 | 79° | 0.75 | 0.731 | 15 | 14° turns, 8° front, 2° back | Turns 14°, frontstretch 8°, backstretch 2° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Bristol, Tennessee | `bristol` | 36.51602, -82.25620 | 329° | 0.533 | 0.523 | 15 | 26° turns, 6° front, 6° back | Turns 24° at the bottom to 28° at the top, straights 4° to 8° (progressive) | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Ridgeway, Virginia | `martinsville` | 36.63438, -79.85217 | 201° | 0.526 | 0.511 | 15 | 12° turns, 0° front, 0° back | Turns 12°, straights 0° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Concord, North Carolina (oval) | `charlotte` | 35.35229, -80.68558 | 195° | 1.5 | 1.463 | 16 | 24° turns, 5° front, 5° back | Turns 24°, straights 5° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Darlington, South Carolina | `darlington` | 34.29366, -79.90610 | 104° | 1.366 | 1.304 | 16 | 24° turns, 6° front, 6° back | Turns 1-2 25°, turns 3-4 23° (24° used), straights 6° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Speedway, Indiana (oval) | `indianapolis` | 39.79316, -86.23886 | 179° | 2.5 | 2.519 | 16 | 9.2° turns, 0° front, 0° back | Turns 9.2°, straights 0° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Avondale, Arizona | `phoenix` | 33.37291, -112.31224 | 107° | 1.022 | 1.034 | 16 | 10° turns, 3° front, 9° back | Turns 1-2 9°, turns 3-4 11° (10° used), the dogleg straight 9°, the other straight 3°; the line is where it has been since 2018, before the dogleg | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Las Vegas, Nevada | `lasvegas` | 36.27449, -115.01263 | 232° | 1.5 | 1.535 | 16 | 20° turns, 9° front, 9° back | Turns 20°, straights 9° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Fort Worth, Texas | `texas` | 33.03722, -97.28427 | 196° | 1.5 | 1.474 | 16 | 22° turns, 5° front, 5° back | Turns 1-2 20°, turns 3-4 24° (22° used), straights 5° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Kansas City, Kansas | `kansas` | 39.11637, -94.83390 | 194° | 1.5 | 1.534 | 16 | 18.5° turns, 10° front, 5° back | Turns 17° at the bottom to 20° at the top (progressive), frontstretch 10°, backstretch 5° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Brooklyn, Michigan | `michigan` | 42.06772, -84.24473 | 195° | 2 | 2.002 | 16 | 18° turns, 12° front, 5° back | Turns 18°, frontstretch 12°, backstretch 5° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Long Pond, Pennsylvania | `longpond` | 41.05239, -75.51093 | 112° | 2.5 | 2.517 | 16 | 9° turns, 0° front, 0° back | Turn 1 14°, turn 2 8°, turn 3 6° (9° used for all three) | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Dover, Delaware | `dover` | 39.18927, -75.52842 | 350° | 1 | 1.028 | 16 | 24° turns, 9° front, 9° back | Turns 24°, straights 9° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Lebanon, Tennessee | `nashville` | 36.04627, -86.40964 | 189° | 1.33 | 1.309 | 16 | 14° turns, 9° front, 6° back | Turns 14°, frontstretch 9°, backstretch 6° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Hampton, Georgia | `atlanta` | 33.38576, -84.31685 | 289° | 1.54 | 1.496 | 16 | 28° turns, 5° front, 5° back | Turns 28°, straights 5° (since the 2022 rebuild) | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Homestead, Florida | `homestead` | 25.45369, -80.40973 | 244° | 1.5 | 1.500 | 16 | 19° turns, 4° front, 4° back | Turns 18° at the bottom to 20° at the top (progressive), straights 4° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Joliet, Illinois | `joliet` | 41.47300, -88.05979 | 145° | 1.52 | 1.529 | 16 | 18° turns, 11° front, 5° back | Turns 18°, frontstretch 11°, backstretch 5° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Newton, Iowa | `iowa` | 41.67377, -93.01477 | 141° | 0.875 | 0.886 | 15 | 13° turns, 10° front, 4° back | Turns 12° at the bottom to 14° at the top (progressive), frontstretch 10°, backstretch 4° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Madison, Illinois | `madison` | 38.65048, -90.13695 | 164° | 1.25 | 1.264 | 16 | 10° turns, 3° front, 3° back | Turns 1-2 11°, turns 3-4 9° (10° used); straights not published (3° assumed) | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Loudon, New Hampshire | `newhampshire` | 43.36306, -71.46204 | 199° | 1.058 | 1.031 | 16 | 4.5° turns, 1° front, 1° back | Turns 2° at the bottom to 7° at the top (progressive), straights 1° | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |

## Road courses (14)

A road course on an oval (Concord's and Speedway's) starts on the oval's frontstretch and is banked where it runs on the oval; its length on the map is the routed course's.

| Track | Id | Start (lat, lon) | Facing | Length mi (published) | Loop mi (map) | Width m | Banking used | Notes | Sources |
|---|---|---|---|---|---|---|---|---|---|
| Watkins Glen, New York | `watkinsglen` | 42.34249, -76.92870 | 4° | 3.45 | 3.373 | 13 | flat (as mapped) | Full course with the long lower loop | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-12-05 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Sonoma, California | `sonoma` | 38.16025, -122.45311 | 342° | 2.52 | 2.556 | 13 | flat (as mapped) | Full course with the long downhill turn (the 1.99 mi short course leaves it out) | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-12-05 · OpenStreetMap course route (ODbL), fetched 2026-12-20 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Austin, Texas | `austin` | 30.13267, -97.64098 | 128° | 3.426 | 3.409 | 13 | flat (as mapped) | Full course, counter-clockwise | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-12-05 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Elkhart Lake, Wisconsin | `elkhartlake` | 43.79809, -87.98963 | 179° | 4.048 | 4.018 | 13 | flat (as mapped) |  | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-12-05 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Concord, North Carolina (road course) | `concordroad` | 35.35247, -80.68552 | 195° | 2.32 | 2.288 | 13 | 24° turns, 5° front, 5° back | The 2024 layout. Oval turns 24°, oval straights 5°, infield flat; starts on the oval frontstretch | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · OpenStreetMap course route (ODbL), fetched 2026-12-20 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Speedway, Indiana (road course) | `indianapolisrc` | 39.79316, -86.23885 | 359° | 2.439 | 2.418 | 13 | 9.2° turns, 0° front, 0° back | The main straight and turn 1 of the oval, then the infield; oval turns 9.2°, infield flat | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-11-18 · OpenStreetMap course route (ODbL), fetched 2026-12-20 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Monterey, California | `monterey` | 36.58630, -121.75676 | 216° | 2.238 | 2.227 | 13 | flat (as mapped) | Counter-clockwise, with the steep downhill chicane | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-12-05 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Braselton, Georgia | `braselton` | 34.14974, -83.81301 | 122° | 2.54 | 2.566 | 13 | flat (as mapped) |  | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-12-05 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Sebring, Florida | `sebring` | 27.45023, -81.35268 | 90° | 3.741 | 3.637 | 13 | flat (as mapped) | Old airfield concrete in places | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-12-05 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Lakeville, Connecticut | `lakeville` | 41.92883, -73.38170 | 114° | 1.53 | 1.495 | 13 | flat (as mapped) |  | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-12-05 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Alton, Virginia | `alton` | 36.56824, -79.20889 | 63° | 3.27 | 3.272 | 13 | flat (as mapped) | Full course | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-12-05 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Lexington, Ohio | `lexington` | 40.68952, -82.63616 | 273° | 2.258 | 2.237 | 13 | flat (as mapped) |  | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-12-05 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Birmingham, Alabama | `birmingham` | 33.53222, -86.62014 | 46° | 2.38 | 2.303 | 13 | flat (as mapped) |  | OpenStreetMap highway=raceway ways (ODbL), fetched 2026-12-05 · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
| Long Beach, California | `longbeach` | 33.76255, -118.19305 | - | 1.968 | - | street | flat (as mapped) | Public streets as they are on a normal day: no barriers | OpenStreetMap streets (ODbL) · The published layout and dimensions of this track (encyclopedia page, read 2026-11) |
