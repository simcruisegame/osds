# OSDS

OSDS (Open Source Driving Simulator) is a realistic driving game that builds the world around the car from real-world data, anywhere in the US.

## World

**Tile**:
One square of the world (a zoom-16 web map tile), the unit the world is fetched, built and streamed in.
_Avoid_: chunk, cell (a Cell is something else)

**Ring**:
The set of Tiles kept built around the car.

**Seam**:
The line where two Tiles meet; roads, ground and banking must match across it.
_Avoid_: tile border, tile edge

**Brush**:
The engine (osds.Brush, World/OsdsBrush) that paints a few marks of wear and weather on a built Tile, each where its cause is: cracks and potholes in a wheel path, leaves at a kerb, streaks under a sill, scree at a cliff's foot. What each surface gets comes from one table, `data/knowledge/brush.json`; the same place gets the same marks at every visit (ADR 0012).
_Avoid_: B.O.G., decals (a mark is one Brush mark; a decal is the engine's thing)

**Ribbon**:
The built surface of one road: carriageway, markings, kerbs, gutters and sidewalks.

**Lane**:
A traffic lane on a road. Only that.
_Avoid_: using "lane" for a working copy of the repo (that is a Worktree)

**Cell**:
A stretch of about 32 m of road with its own context (land use, roadside, region).

**Place graph**:
The facts and rules about a place that decide what its buildings, roadside and furniture look like.

**Map helper**:
The separate background program that downloads and prepares map data for each Tile.
_Avoid_: atlas (for this)

**Aerial imagery**:
The photographs from above that colour and inform the ground.
_Avoid_: atlas (for this)

**Atlas**:
The in-game screen where the player searches for a place to drive.

**Hero road**:
One of the fixed roads used to compare builds over time (Ocean Drive, the Dragon, Nebraska, Big Sur).

**Random US place**:
A start drawn from the test-place list so every change is judged away from the Hero roads too.

**Place recipe**:
The summary of one Tile's character (what kind of place it is, how dense lights, signs and objects are, what its surfaces and sign style look like) that every world system follows.
_Avoid_: place profile, tile style

**Material knowledge**:
The one table of real surfaces (asphalt, concrete, brick, glass, grass, soil...) with how light interacts with each (base colour, specular, roughness), how each changes when wet, aged, dusty or in season, and where its patina goes. Every number has a source or says "(estimate)". ADR 0008.
_Avoid_: material library (that is the texture files), PBR table

**Material layer**:
The part of the world build that gives every road, wall, roof and patch of ground its material from Material knowledge and the place's data (map tags, building inventory, aerial photo, climate, season).
_Avoid_: texture pass

**Transition**:
Where two materials meet: a band with a width, a shape and spill (dirt, gravel, grass over the edge), chosen by setting (city kerb, rural shoulder, gravel road...). Never a line. ADR 0008.
_Avoid_: seam (a Seam is where two Tiles meet), edge line

**Surface knowledge**:
The rules about how real surfaces age and weather (where puddles, oil, cracks, dirt, grime, moss, rust and wear appear) that the materials follow everywhere.
_Avoid_: detail rules, weathering table

**Hive**:
The one shared knowledge layer that every system reads and feeds: the Vocabulary, the knowledge rules (Material knowledge, Place graph, Transitions, car data), each Tile's knowledge and the live facts. Many readers, one writer per channel. docs/hive.md.
_Avoid_: hive mind (in code and docs), blackboard

**Vocabulary**:
The list of ids in `data/knowledge/vocab.json`: each surface once (its Material knowledge id) and how the tyre, the scan, the tile layers and the id view name it.
_Avoid_: surface map, id table

**Channel map**:
The list in `data/knowledge/channels.json` of every per-cell or per-vertex channel the world writes, with its one writer and its readers.
_Avoid_: mask list

**World cache**:
The generated results for each Tile (the finished Tile itself, Place recipe, cleaned Aerial imagery, AI-made surface detail) saved on the player's disk and reused on later visits.
_Avoid_: map cache (that holds raw downloads)

**Data pack**:
World data for an area built ahead of time and shipped with the game, so the area loads without live requests.

**Request budget**:
The most requests per kilometre driven that OSDS may make to one public service.

**Race track**:
A real oval or road course the player can pick, built from map data and published banking.

**Start box**:
The painted bay on a Race track's start straight, 60 m behind the start/finish line. A driver who stops in it gets the Track menu.
_Avoid_: start marker, pit marker

**Track card**:
What open data knows about one Race track (`data/tracks/cards/<id>.json`): its course, buildings, stands, barriers, grounds and more, each fact with its source and how sure it is (measured, published, mapped, inferred, or missing).
_Avoid_: track profile, track info

**Track menu**:
The menu the Start box opens: a Hot lap, or a race with the number of cars, the drivers' level and the laps.

**Chequered flag**:
The end of a race: shown to the first car to finish its laps, and from then on to every car at its next crossing of the line, whatever laps it has done. The White flag goes out when the leader begins the last lap.

**Track limits**:
In a race, gaining distance round the lap with the whole car off the track. Two warnings, the black and white flag on the third, a 5 s penalty for the fourth and each one after.
_Avoid_: corner cutting penalty

**Hot lap**:
A timed lap alone on a Race track, against the ghost of the car's best valid lap there.

## Cars and driving

**Drivable car**:
A car the player can pick and drive. In 3.0 there are exactly four: roadster, Mid-Engine V8, Biggie, Danke (ADR 0007; the All-Wheel Coupe waits). The Mid-Engine V8 left the picker in December 2026 until it has a clean model (ADR 0011).
_Avoid_: car (when it matters which kind)

**Traffic car**:
A car the game drives as traffic. Traffic cars are never offered in the car picker.

**Player car**:
A car a player adds as a folder of data (Car file, presentation profile, glTF model) in the player cars folder, outside the game's own files. It loads only after the safe-load check.
_Avoid_: mod (a player car holds no code)

**Car file**:
The data file that describes one car: its real-world numbers, model, tuning ranges and sources.

**Trim**:
One version of a car (year, engine, options). Each Drivable car ships in one Trim.

**Bench**:
A repeatable, scripted test of one car against published numbers (0-60, 70-0, skidpad, step steer and others).

**Band**:
The pass range for a Bench result, taken from a real road test or standard.

**Garage**:
The screen where the player sets a Drivable car's paint, wheels and ride height, saved per car.

**E-brake**:
The game's handbrake on the rear wheels, available on every Drivable car for handbrake turns, whatever the real car's parking brake is.
_Avoid_: handbrake (when the real car's parking brake is meant)

**ESC**:
Electronic stability control: the system that brakes single wheels to stop a skid.
_Avoid_: stability assist, traction control (a different system)

**Differential**:
The part that shares drive torque between two wheels or two axles. OSDS knows four kinds: Open, Bias, Active lock and Coupling.
_Avoid_: diff (in docs)

**Bias differential**:
A Differential that can send more torque to the slower wheel, up to a fixed ratio (a Torsen works this way).
_Avoid_: LSD (too broad)

**Active lock**:
A Differential whose locking is set moment by moment by the car's computer (the Mid-Engine V8's eLSD; Danke's rear lock with brake vectoring).
_Avoid_: eLSD, PTV (brand names for kinds of Active lock)

**Coupling**:
A clutch between the front and rear axles that sends torque to the second axle only when the first one slips or the computer asks (the All-Wheel Coupe's centre clutch).
_Avoid_: Haldex (a brand)

**Gamepad**:
The player's handheld controller (an Xbox controller).
_Avoid_: pad

**Test pad**:
The flat, empty surface the drive robot and Benches use.
_Avoid_: pad

## Testing and release

**Drive robot**:
The scripted driver that drives a car through set manoeuvres or along a road for tests.

**Preflight**:
A recorded set of Drive robot runs over Hero roads, Random US places and Race tracks, judged for spins, jolts, pop-ins and flashes.

**View check**:
Fixed camera views captured and judged automatically.

**Launch and look**:
The rule that nobody calls a change working until they have run the game and looked at the captured frames.

**Done-test**:
The check that decides when a piece of work is finished.

**Long drive**:
A scripted 100-mile highway drive at speed that checks streaming, frame time, memory and Request budgets.

**Release candidate**:
A packaged build that is a candidate to ship, given one full release test.

## People and work

**Owner**:
The person who owns OSDS and approves each release.

**Coordinator**:
The main session that plans, reviews, merges and runs QA.

**Thread**:
A session that does one area's work in its own Worktree.

**Worktree**:
A separate working copy of the repository on its own branch, used by one Thread.
_Avoid_: lane

**Cycle**:
The work toward one version, from plan to release.

**Spec**:
A GitHub issue that states one area's goal for a Cycle: the problem, the solution, user stories and decisions.

**Ticket**:
A sub-issue of a Spec that delivers one complete, testable slice of it, with links to the Tickets that block it.
_Avoid_: task, story

**Integration branch**:
The branch where a Thread gathers its finished Tickets before one pull request to main.
