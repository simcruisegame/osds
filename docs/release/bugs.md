# Release bugs (from 2.0.0)

Bugs found by the release gate (`docs/release/driving-checklist.md`). Each bug has a short repro, the owner (the thread that owns the area) and a status.

Owners: **release** (this gate; fixed on `release/v2.0.0`), **physics** (lane1), **cars** (lane2), **buildings** and **world** (lane3), **live** (lane-live), **place** (lane-place).

## Found during the 4.3 preflight

| Bug | Evidence | Area | Status |
|---|---|---|---|
| Roads could draw the Unreal fallback material | Bristol and Chicago preflight logs from candidate `3cab8839`. The asphalt shader called a hash macro before it was defined. | world | Fixed in `d80a25a8`. Both routes passed the 1920×1080 rerun, and the checks now flag OSDS material fallback. |
| Dark patches cross Bristol's banking | Candidate `d80a25a8`, Bristol review frames 014 and 015 at 30.2 and 34.1 s. The car stayed on the road, with no recorded step or gap. | tracks | Open |
| Painted skid marks at Bristol had edges like saw teeth | Bristol review frames 004 and 005 of the 2026-12-22 run. The road shader measured the marks with each road face's own direction. | tracks | Fixed in code, not yet seen in the game. `M_OSDSAsphalt` must be saved again. Test: `OSDS.World.SkidMarks.StraightEdges` |
| The outside wall and catch fence have small steps or doubled panels at six ovals | `OSDS.World.Tracks.OvalCatchFenceRoads`, 2026-12-22: Indianapolis 54 loose and 14 doubled panels, Daytona 18 and 2, Kansas 5, New Hampshire 8, Michigan 2, Gateway 2. The new wall (`osds.Track.WallByLap` 1) closed the 3.5 m gap at Kansas; the old wall has such faults at more ovals. | tracks | Open. The test holds each count as a ceiling. |
| Bristol briefly shows Pit Road as the place name while the car is on the bank | Bristol review frames 003, 004 and 016. | tracks | Open |
| The newer stock car's tachometer can differ from the engine reading | Bristol review recorded 23 readings outside tolerance and a 249 rpm error at the 95th percentile. | car presentation | Open |
| Chicago missed its native Ultra frame-time target | The initial 3440×1440 preflight on `3cab8839` measured 50.7 ms at the 95th percentile without recording and flagged one stuck traffic car. It also had an asphalt shader error. The 1920×1080 rerun on `d80a25a8` measured 37.8 ms while recording, with no stuck traffic. | performance / traffic | Native sign-off pending |

## Found by the gate

| # | Bug | Repro | Owner | Status |
|---|---|---|---|---|
| R1 | Corvette C8 0-60 mph is slower than published | `scripts\check.ps1 -Filter OSDS.Vehicle.CarTrack.meridian_z`: 3.22 s with a 1 ft rollout (coordinator figure, 4de89c5) against Car and Driver's 2.8 s | physics / cars | open: waits for the C8 on the TMeasy tyre |
| R2 | Shipping compile warning C4701 "potentially uninitialized local variable 'Best'" | `Build.bat OSDS Win64 Shipping`: `Source/OSDS/Private/Knowledge/OsdsPlacePhotos.cpp(150)` | release | fixed: `Best` starts at zero (Kept has at least 200 colours, so it is always set) |
| R3 | Model 3 oversteers on the TMeasy tyre | `OSDS.Vehicle.LiftOff.model3`: understeer gradient -0.14 deg/g (band 0 to 8), SPIN at 0.7 g (peak beta 45 deg). Came with 4de89c5 | cars | fixed on main d5eefb2 (front-biased anti-roll bars, +0.21 deg/g). Known issue for 2.0.0: a spin remains in the 0.7 g trail-brake case (no stability control model) |
| R4 | Drive robot: the 1965 Mustang spins in the turning launch at 70 % trigger (rear slip 41 deg) | `scripts\drive-robot.ps1 -Cars mustang65`, `launch_turn_trig70` | physics | KNOWN ISSUE for 2.0.0. The physics thread judges it NOT realistic: an open differential splits the torque equally while the inside wheel flares, so the car should not step out this far. The robot records it for the Mustang without judging it until the differential is fixed |
| R5 | Tuning menu P1s: ride height had no effect, Y reset with no confirmation, small low-contrast text | team review of the tuning menu (4abe190) | physics | fixed on main 81a88f0; re-test in the Shipping build (row N6) |
| R6 | The Shipping game hangs at exit: the window closes, the process stays for ever with no CPU | any Shipping run that quits (self-test, perf, latency probe), 6 of 6 since the AI detail engine started at every drive. Stack (cdb): the C runtime's atexit destructor of `FOsdsNeuralDetail::Get()`'s static instance releases the ONNX Runtime environment, whose thread-pool destructor waits for workers that wait for the loader lock held by the exiting thread | live (fixed by release) | fixed: the instance is created on the heap and never destroyed. Also, NVIDIA Reflex (first suspected) is off by default and is turned off before exit |
| R7 | The fields in Nebraska are bright green in November | `-OsdsStart=40.56724,-96.5909 -OsdsUtc=2026-11-12T17:00:00Z`: Princeton Road between saturated green fields ([`docs/images/release-2.0.0/09-rural-gravel-road-nebraska.jpg`](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/images/release-2.0.0/09-rural-gravel-road-nebraska.jpg)); real fields are brown stubble after the harvest | world | open (routed): ground colour should follow the season and the crop (live NDVI or the snow layer's MODIS source) |
| R8 | At night on an unlit rural road the low beams light the road to about 45-50 m | `docs/release/evidence/night.txt`: rural night cockpit capture, road brightness down the lane falls to 3/255 at about 50 m | cars | open (minor, routed); the rule asks for about 60 m |
| R9 | The lowered NB stops 3.3 % shorter than its estimated target after the ride-height fix | `CarTrack.nb2001_lowered`: 70-0 154.8 ft against the 160 ft estimate (81a88f0 lowered the body 20 mm) | physics | FYI: the target is an estimate, not a test of the car |

## Test escapes seen by the Owner at Laguna Seca (2026-12-05)

The Owner watched the race pre-flight (`scripts\preflight.ps1 -ShowWindow -Roads track-lagunaseca -Cars nb2001_lowered -Seconds 90 -ExtraArgs "-OsdsHelpers=2 -OsdsRace=3"`, run `Saved/Review/20261205-064442-6256eba9d-preflight`). The pre-flight passed. No check looks at these faults, so each one escaped.

| # | Bug | Run and evidence | Owner | Status |
|---|---|---|---|---|
| L1 | The racing line climbed over the race cars | The road-height trace hit any visible object, so a car's roof counted as road | tracks | fixed: the trace now hits only the world's static ground; check: frames with a car on the line |
| L2 | The racing line looked like a flat neon strip floating over the road | It was drawn as an unlit camera-facing debug line in full green | tracks | fixed: the line is now a strip of lit road paint lying on the surface (lane-paint albedo) |
| L3 | The hill grass is flat and looks like clay | Frame 002 and the Owner's frame: no grass blades or tufts, an even pale tan-green | world | open: compare with real photos of the Laguna Seca hills |
| L4 | The track surface is almost white | Frames 000 to 011: the asphalt reads as pale concrete | world | open: measure the asphalt's albedo on screen against real track asphalt (about 0.05 to 0.12) |
| L5 | The side mirror shows a blocky, low-resolution picture | Frame 002, the right mirror | car | open |
| L6 | The buildings by the track are plain grey boxes | Frames 002 and 005 | world | open: shapes and detail from the place graph and open asset kits |
| L7 | The car's steering wheel and dash turn light grey in some frames | Sheet frames 6 to 8 | car | open |
| L8 | The test drive at the track was slow (about 15 m/s), so the frames did not show race speed | Pre-flight robot follows the lane at a cruise | tools | fixed: `-OsdsRaceBot` lets an Ace driver drive the player's car on the racing line |
| L9 | In a race the AI cars spun and went off, most at the Corkscrew and Turns 2 and 3 | Telemetry (`-OsdsRaceLog=0.1`): slides past 8 degrees at 0.75 to 0.8 g, off the brakes too; the drivers planned 0.88 g, braked hard while turning, ignored the 6 to 10 degree downhill and had no answer to a slide | race AI | fixed: a grip margin per level, braking inside the friction circle (as planned and as the corner leaves), braking zones that start on time, the slope learnt along the line, and a catch for a slide (wheels to where the car goes, ease the throttle, release the brakes). Same race after: 2 laps, 6 cars, no spin, no car put back, worst slide 7.5 degrees |
| L10 | From the driver's seat the road is hidden under the dash top and no bonnet shows | Cockpit frames of the 2026-12-05 race | car, camera | open |

## Found by the track course check (2026-12-05)

`OSDS.World.Tracks.Data` measures each track's course line (`data/tracks/tracks.json`, from OpenStreetMap raceway ways) against its published length.

| # | Bug | Run and evidence | Owner | Status |
|---|---|---|---|---|
| T1 | Sonoma's mapped course is the 1.99 mi Cup layout, not the 2.52 mi full course its card names | course 2.002 mi; the full course's extra loop is not in the outer boundary curate.py takes | tracks | data fixed for 4.3, not yet driven: the full course is routed (the same ways as OpenStreetMap's circuit relation 20390457), 2.556 mi against 2.52 published |
| T2 | Barber's course is 3.2 % shorter than the published 2.38 mi | course 2.304 mi (the test allows 3.5 % for Barber only) | tracks | looked at for 4.3, nothing to route: the map holds one closed course (way 237456804) and no other layout. 2.38 mi (Wikipedia, the track) and 2.3 mi (indycar.com) are both published; the map agrees with 2.3 |
| T3 | The Charlotte Roval and the Indianapolis road course have no course line (no turn helpers): their outer boundary is the oval | `scripts/tracks/curate.py` skips them | tracks | data fixed for 4.3, not yet driven: Roval 2.288 mi (2.32 published; 2.28 in other reports), Indianapolis road course 2.418 mi (2.439 published). Its start now faces north, the way that course runs; it faced south. Both start lines moved onto their own course |

## Found by the world look pass (2026-12-12)

| # | Bug | Evidence | Area | State |
|---|---|---|---|---|
| W1 | Saw-tooth ridges on banks beside minor rural roads at bends and joins (up to about 1.4 m teeth along the road) | OSDS.World.Terrain.BankSmoothAlongRoad reports them on the Laguna Seca fixture (South Boundary Road); the track's run-off banks are fixed | world | open: the worst one (141.8, 258.9 m in the fixture) is a straight step of about 1 m between ground lowered under a mapped line that has no ribbon (the RowSegs carriageway cap) and the untouched ground beside it; filling the wedges outside bends and fading sections past road ends did not change it (tried 2026-12-12) |

## Found by the 4.0 loop 5 drives (2026-12-05)

`scripts\preflight.ps1 -ShowWindow -Roads atlanta-suburb,track-sebring -Cars nb2001_lowered -Seconds 390` on `claude/project-thread-ph47pi`. Run in `Saved/Review/20261205-032020-5f8db2aad-preflight`.

| # | Bug | Run and evidence | Owner | Status |
|---|---|---|---|---|
| L1 | Marietta, Church Street Northwest: the ground covers the right-hand carriageway, the robot drives "on the road" across grass (offroad 0 s) and hits a brick building at 39 mph | `atlanta-suburb` frames 067-071 (225-246 s, 3779-4033 m, 33.97055,-84.55056 to 33.96829,-84.55020): a grass mound over the road with its yellow line showing at its edge; the car stops against the building at 4033 m. Earlier drives ended at 1847 m and never reached it. Not from the loop 5 house details (they sit behind the kerb, on houses only) | world | open |
| L2 | A parked crossover on Ocean Drive shows its maker's model lettering ("CR-V") on the tailgate, against the no-badges rule | `ocean-drive` start frame, graphics review 2026-12-05 (`C:/aiwork/graphics-review/noon-clear-cockpit/ocean-drive`) | cars | open: remove the lettering from the traffic model's texture |

## Found by the 2.2 nightly (2026-11-17, main cedfcc1)

`scripts\preflight.ps1 -Roads randomus,hard -RandomCount 10` at Ultra, five cars (Miata, C8, Mustang 65, Mini, Camaro): 110 drives, 60 passed. Runs in `Saved/Review/20261117-223244-cedfcc1-preflight` (C:/sc/v204).

| # | Bug | Run and evidence | Owner | Status |
|---|---|---|---|---|
| N1 | Road and building tiles were never in the ray tracing scene: hardware Lumen (High and Ultra) saw no streets or buildings in its reflections and bounce light | every run: ensure "StaticMesh [SM_OsdsTile_x_y] missing RayTracingProxy" (StaticMeshSceneProxy.cpp 385), 110 of 110 crash folders | coordinator | fixed on `qa/raytracing-tiles`: the runtime tile mesh gets its ray tracing representation from its one LOD |
| N2 | A start point with no road in its 3 x 3 tiles left the car on the sea or the slope; every car "moved 0 m" | `rand-coast-6` (39.80421,-74.03156, the Atlantic off New Jersey), `rand-mountains-9` (39.39217,-105.68159, Colorado back country) | coordinator | fixed on `qa/raytracing-tiles`: the start steps out in rings of tiles (up to about 8 km, kept as longitude and latitude because the floating origin moves) until one has a road. New hard place `jersey-sea` passes (698 m); `rand-mountains-9` passes the start (557 m) |
| N3 | Glenwood Canyon: 150-390 m/s^2 jolts at 957 m, exactly on a tile corner (viaduct) | `glenwood`, all five cars. Border-surface log (20261118-081151): the road is 1798.59 m on tile 13245_24914 and 1799.10 m 4 m on, on tile 13245_24913: a 0.5 m step where the two tiles' builds of I-70 meet | world | open: the seam contract does not hold on this carriageway |
| N4 | Mackinac Bridge: 236 m/s^2 jolt at 397 m (tile border mid-span), then the Miata left the deck and fell 4.5 m to the water (same seam as H4) | `mackinac-nb2001_lowered` frames 5-6. Border-surface log (20261118-081151): at 397-398 m no tile surface 4 m behind the car (a hole at the border of 17343_23363 / 23364), and a bridge-actor deck at 183.97 m over the tile road at 183.11 m (0.86 m lip). Rerun 20261118-131913: the first seam is smooth now, the car reaches 833 m, then at the 23364 / 23365 seam a stretch of the deck is built at the lake's level (176.7 m): a hole, the 0.86 m lip, and a 6.5 m fall | world | fixed in 3.0 (bridge flag follows the seam contract; test OSDS.World.BridgeFlagAcrossSeam); drive Mackinac to confirm |
| N7 | With tiles in ray tracing, development builds printed a red "RAY TRACING GEOMETRY - ALWAYS RESIDENT MEMORY EXCEEDS 20% OF THE BUDGET (116 MiB / 400 MiB)" over the drive | `glenwood` rerun 20261118-131913 | coordinator | fixed on `qa/raytracing-tiles`: pool 800 MB, warning at 50 % |
| N5 | Camaro and Mustang 65 spins | `bridge-5`, `forest-8`, `dragon` | cars | routed to cars-driving |
| N6 | Smaller border jolts (8-60 m/s^2) | `million-dollar`, `forest-8`, `suburb-3`, `us-50-nevada` | world | open |

## Found by the 2.0.4 bug hunt (2026-11-17)

`scripts\preflight.ps1 -Roads hard,randomus -RandomCount 6 -Seed 20261117 -Cars meridian_z -Seconds 45`: 12 hard places and 6 random US points; 12 passed the first time. Runs in `Saved/Review/20261117-*-preflight` (the C:/sc/v204 checkout).

| # | Bug | Run and evidence | Owner | Status |
|---|---|---|---|---|
| H1 | No start on the Mackinac Bridge: the car was put on the lake beside it | `mackinac`: START FALLBACK, 3219 of 3219 stations "near a junction" (the two one-way decks touch side by side) | world | fixed: second start pass takes a side cut over 60 m for a parallel carriageway (`JunctionCuts`) |
| H2 | A building across the motorway on the Mackinac Bridge (the tower's mapped outline); the car hit it at 64 mph | `mackinac` frames 4-6, jolt 89.9 m/s^2 | world | fixed: no building in a public road's driving space with under 4.5 m clear |
| H3 | Long bridges dipped to the water at the helper's 2 km vector-tile cuts | `mackinac` jolt at a z14 tile edge (y = 23364) | world (helper) | fixed: cut ends take the other side's height, else a level deck (`lab/check-bridge-decks.mjs` 5-6) |
| H4 | The Mackinac Bridge still throws the car at that border mid-span (decks now meet in the helper) | `mackinac` rerun 20261117-041149: wheels off 1.3 s at 393 m | world | fixed in 3.0 with N4; drive Mackinac to confirm |
| H5 | High Five interchange (Dallas): 3-11 m "road steps" where decks stack | `high-five`, steps at 98-130 m | world / QA | open: probe artefact or a real gap, not yet told apart |
| H6 | Lombard Street: the robot stops after 73 m | `lombard` | QA | open (robot) |
| H7 | A jolt at a tile border on US-550 near Ouray | `million-dollar`, 1 border jolt | world | open (minor) |
| H8 | ESC "on a straight road" counted the lamp hold after a catch in a bend | `bay-bridge-tunnel` 0.6 s | QA tool | fixed: counts braking or cutting only |
| H9 | Pikes Peak test point was 900 m from any road | `pikes-peak` | QA tool | fixed: the point is on the highway (passes) |

## Found by the pre-flight (29b12ea, 2026-11-13)

Run `scripts\preflight.ps1` on 29b12ea: `Saved\Preflight\20261112-211916\report.md` (D:\sc\lane-view). Frames are at 10 a second from the start of the 60 s drive.

| # | Bug | Run, frame and evidence | Owner | Status |
|---|---|---|---|---|
| P1 | A touch with a traffic car flings the player car at hundreds of mph | `dragon-mustang65`, frames 128-176: in a left curve at 30 mph the Mustang meets an oncoming dark SUV; the next frames read 292 mph in R, then 99, 115, 204 and 195 mph off the road into the woods (body jolt 774 m/s^2 at frame 172). `big-sur-mustang65`: the car tumbles in a curve, then reads 801 and 424 mph (jolt -1471 m/s^2 at frame 464, 2398 m in 60 s). Evidence: [`evidence/preflight-29b12ea-dragon-mustang65-f128-176.jpg`](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/release/evidence/preflight-29b12ea-dragon-mustang65-f128-176.jpg), [`evidence/preflight-29b12ea-big-sur-mustang65-sheet.jpg`](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/release/evidence/preflight-29b12ea-big-sur-mustang65-sheet.jpg). The robot may have cut the curve (it steers by pure pursuit), but a contact must not give such speeds | physics (with traffic) | fixed by the contact guard v2 (main e10835b, release 977aaed on 11d3c79): the speed may rise by at most 3 g and the spin by 40 rad/s^2, every step, cap 12 rad/s. The first guard (11d3c79, 0.5 m/s + 6 g per step) stopped the one-frame jump but not a contact that pushed for several frames: a parked Corvette reached 49 and -65 mph ([`evidence-2.0.2/p1-linear-dragon-corvette-run2.jpg`](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/release/evidence-2.0.2/p1-linear-dragon-corvette-run2.jpg)) |
| P2 | Road step of about 10 cm at a tile border on CA-1 | `big-sur-meridian_z`, frame 266, 450 m from the start: road surface step 9.9 cm and a body jolt of -15.7 m/s^2 at the tile border; the view shakes in frames 258-270 ([`evidence/preflight-29b12ea-big-sur-meridian_z-f258-270.jpg`](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/release/evidence/preflight-29b12ea-big-sur-meridian_z-f258-270.jpg)). The Mustang run at Big Sur also logs a 25 cm step, after its crash | world (seams) | open |
| P3 | Strong motion blur on near objects at 25-30 mph | every Ocean Drive sheet: parked cars and buildings at the side are smeared in most frames at 28 mph (`Saved\Preflight\20261112-211916\ocean-drive-*-sheet.png`) | release (look) | open (minor): check against a real dashcam at the same speed |
| P4 | About 1.3 m with no road surface under the car on US 129 | `dragon-nb2001_lowered` and `dragon-mustang65` on 7fa5b8a (`Saved\Preflight\20261112-232928\report.md`): both cars, at the same place about 515 m from the start in the hairpins, the trace down under the car centre finds no asphalt for 1.27 m between road samples (on 062f1c6 the probe 2.5 m ahead found it too, at 515-516 m). Shorter than a frame at 16 mph, so the video does not show it; no jolt. Likely a crack or a missing strip of the road mesh (a seam or a junction), to look at in the editor | world | open |

## Found by the 2.0.2 release pre-flight (841633c = freeze 30ca1e2, 2026-11-13)

Run `scripts\preflight.ps1` on 841633c: `Saved\Preflight\20261113-001655\report.md` (D:\sc\lane-release), 9 of 12 runs passed. Dragon Mustang failed on P4 (no road surface for 1.43 m at 515 m). P1 (fling after a traffic contact) was not seen in the 12 runs, but it was NOT fixed by 611f955: the Shipping drive capture (`-OsdsDriveCapture`, Miata, Tail of the Dragon, stick held straight) met a traffic Corvette at 21 mph and then read 97, 249 and 202 mph over the forest ([`evidence-2.0.2/shipping-dragon-miata-p1-fling.jpg`](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/release/evidence-2.0.2/shipping-dragon-miata-p1-fling.jpg)). Fixed by the contact guard v2 (977aaed); the release was gated again on it, with a traffic drive at a linear trigger.

| # | Bug | Run, frame and evidence | Owner | Status |
|---|---|---|---|---|
| P5 | About 1.3 m with no road surface at a tile border on CA-1 | `big-sur-mustang65`, 441 m from the start: "no road surface for 1.30 m", then a body jolt of -8.7 m/s^2 at 442 m at a tile border (frame 279). The Miata and the Corvette passed the same place (max steps 3.2 and 4.8 cm). Not the 10 cm step fixed in 52e9779. Intermittent: a rerun on 841633c passed (`20261113-004144`, no gap, max step 3.2 cm), and all three Big Sur runs passed on c987ced. On the final release commit (`20261113-083923`) the same seam failed all three cars: a jolt at a tile border at 436-443 m (Miata -8.5, Mustang 8.4 m/s^2) and a 6.8 cm road step with jolts of -12.7 m/s^2 at 457-469 m (Corvette, where P2 was). The seam result depends on the order the tiles build in | world (seams) | open, known issue in 2.0.2 |
| P6 | The forest beside the road drops out for a frame, and the cabin exposure flickers | `dragon-nb2001_lowered`, 4 flash frames: at about 10.3-11.5 s and 45.5-46.4 s the cabin goes light and dark from frame to frame; at about 45.8 s the trees vanish for one or two frames and open grassy hills show, then the trees come back ([`evidence-2.0.2/preflight-841633c-dragon-nb2001_lowered-45s.jpg`](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/release/evidence-2.0.2/preflight-841633c-dragon-nb2001_lowered-45s.jpg)). The 29b12ea pre-flight also failed this run on flash frames, so it is older than 2.0.2. Repeatable: a rerun on 841633c failed again with 5 flash frames (`20261113-003951`) | world (vegetation) / release (look) | open, known issue in 2.0.2 |
| P7 | The Miata has no ABS: a hard brake trigger press (about 60 %) locks the front wheels, and then the car cannot turn | reported for the 2.0.2 release (2026-11-13). The NB as tested has no ABS, so locked fronts and no steering are what the real car does at that pedal; the trigger reaches lock-up early in its travel | physics / cars | known issue in 2.0.2: press the trigger less to steer while braking |
| P8 | Light throttle at low engine speed is weak, as in 2.0.1 | the throttle-plate model (f73c82e) is off again in 11d3c79 because, with the tuned trigger curve, turning launches spun (drive robot). At a fixed 45 % trigger the drive capture's Miata does not pull away on the Tail of the Dragon start; the Corvette reaches about 20 mph | physics / cars | known issue in 2.0.2: press the trigger more to pull away; returns with the trigger curve retuned |

## Code review (12 items, verified 2026-11-12 against main 391cffc)

| # | Bug | Verdict and evidence | Owner | Status |
|---|---|---|---|---|
| CR1 | Physics in slow motion when a frame takes more than 33 ms | CONFIRMED: `Config/DefaultEngine.ini` sets no `MaxPhysicsDeltaTime`, so the engine default 1/30 s applies; `PhysLevel.cpp` passes it to `SetUpForFrame`, which clamps the frame's physics time. Below 30 fps the car runs slower than the clock. | physics | fixed on main 8f7aecb (MaxPhysicsDeltaTime 0.1: 12.67 s of physics in 12.66 s at 12 fps) |
| CR2 | No frame cap, VSync or frame pacing; default preset maybe too heavy for a 28 W GPU | CONFIRMED (no `t.MaxFPS`, `r.VSync` or frame-rate limit in the config). Fix in this release: see row G of the checklist. | release | fixed on release/v2.0.0: 60 fps cap (osds.FrameCap), Max-Q GPUs start on Medium (cebd03a); row G |
| CR3 | Non-ABS Miata can lock its rear brakes first | CONFIRMED in code: `OsdsVehicleSim.cpp` uses fixed `FrontBrakeTorqueNm` / `RearBrakeTorqueNm`, no load-dependent proportioning. The rear-lock-first effect is not measured yet (needs a brake-in-turn bench, ISO 7975). | physics | open (routed to physics): needs a brake-in-turn bench (ISO 7975) and a proportioning model |
| CR4 | Head motion and g-meter jitter | CONFIRMED and FIXED: they differentiated the velocity over the frame time while the 360 Hz physics gives 5, 6 or 7 new steps per 60 fps frame (about 17 % jitter). Now over the physics time (`FOsdsDriveTelemetry::SimTimeS`); new test `OSDS.Gameplay.Camera.PhysicsTimeNoJitter`. | release | fixed |
| CR5 | Manual clutch has no stability cap and never locks | CONFIRMED: the manual branch (`OsdsVehicleSim.cpp`, `ManualClutchCouplingNmPerRadPerSecond`) has no 1/(dt x inertia) cap like the automatic's, and the clutch is viscous (it slips by a small amount for ever). | physics | fixed on main 81a88f0 (the manual clutch locks and has a stability cap) |
| CR6 | Banking near tile edges, rural minor roads, seam crests | CONFIRMED for the first two: superelevation runs out to 0 over 30 m (`PinSpanM`) at each tile boundary; `DesignSpeedKmh` gives 0 (no banking) to all roads below secondary. Seam crests: plausible, not measured. | world | fixed on main e35a9a2 (banking across tile seams and on tertiary/unclassified roads) |
| CR7 | Tile install stalls (30-90 ms) | PLAUSIBLE: one tile per frame is installed on the game thread (`OsdsWorldStreamer.cpp`, mesh sections and collision). See the soak's worst frame (row K1). The physics-thread trace race was not shown. | world | fixed on main 47a9edf (tile install spread over frames: worst frame 136 -> 35 ms) |
| CR8 | Recover makes the camera swoop | CONFIRMED and FIXED: `ResetVehicle` only queues the reset for the physics thread, so the snap on the request frame came before the car moved. The camera manager now snaps on the frame it sees the car jump (farther than it can drive in the frame, or turn more than 45 degrees). | release | fixed |
| CR9 | Engine-sound limiter fixed at 6950 rpm | CONFIRMED: `FOsdsInlineFourSynth::LimiterRpm = 6950` for every car (NB fuel cut 7250, Mustang 5000, C8 6600), so the Mustang and the C8 never sound their limiter and the NB sounds it 300 rpm early. | cars | fixed on main ff35887 (the limiter sounds at each car's fuel cut + 200 rpm; OSDS.Audio.Limiter) |
| CR10 | Pad: LT brake and LB clutch on the same finger; HUD on L3 | CONFIRMED and FIXED: clutch A (hold), parking brake B (hold), shift up/down RB/LB, gearbox D-pad right, engine restart D-pad left, HUD X. `docs/controls.md`, HUD hints, the self-test and `OSDS.Gameplay.Input.BindingsMatchControlsDoc` updated. | release | fixed |
| CR11 | Engine braking about half of the real value | CONFIRMED as an estimate: NB friction is 10 + 0.002 x rpm N m (16 N m at 3000 rpm); a 1.8 L engine with a closed throttle (friction and pumping, about 2 bar) gives about 30 N m. | physics | fixed on main 81a88f0 (NB engine braking raised) |
| CR12 | Benches step the game at 1/60 s; drive robot drives no C8 or Mustang | Robot: FIXED, `scripts\drive-robot.ps1` now drives nb2001, nb2001_lowered, mustang65 and meridian_z. Benches: CONFIRMED in part: Chaos steps at 1/360 s, but the game frame is fixed at 1/60 s, so frame-rate-dependent game-thread code is not tested by the benches. | physics | robot fixed (release); bench game frame fixed: `OSDS.Vehicle.FrameRateMatrix` drives the same 6 s at 1/15, 1/30, 1/50 and 1/144 s game frames (physics-step controls identical; game-thread controls within 0.4 m at 15 fps) |
| Q21-1 | Camaro spins on the Mackinac Bridge at full throttle (QA 2.1, rand-bridge-5) | CONFIRMED by the robot: rear slip 65 deg, 17 s off the road; the Mini and the Miata passed the same run. No traction or stability control, as the real 1987 car. | cars | open for 2.2 (throttle model, rear grip check) |
| Q21-2 | Jolt at a tile border (QA 2.1, rand-suburb-3, Mini) | CONFIRMED: one border jolt; the known tile-seam issue. | world | open |

## Found at the water test places (2026-12-05)

Pre-flight `Saved/Review/20261205-103351-2dd990bad-preflight` (`-Roads us-madison-wi,us-primm-nv,us-tucson-az,us-lasvegas-nv -ExtraArgs -OsdsScanView`).

| # | Bug | Repro | Owner | Status |
|---|---|---|---|---|
| W1 | The car falls off the West Cheyenne Avenue overpass onto I-11 in Las Vegas | `-OsdsStart=36.2190,-115.2510` (nb2001, 30 s): road steps at 205-247 m (36.21813, -115.24863), max 19 cm, then 0.7 s with the wheels off the ground and the car lands on the freeway. The log says `Bridge span 11787_25685/r7` and `/r8` (the two parallel decks of the divided road) had faces removed over 11-12 m as "inside another carriageway at its level". It is not known if this is new: the road-edge grading of 93cba54 skips bridge stations, but the run did not compare with an older build | world | open |
| W2 | `-OsdsScanView` crashed the game: the class-view PNG loaded the ImageWrapper module on a tile worker (assert NotLoadedByGameThread) | Madison run above, `OsdsScan::WriteClassView` | world | fixed: the module loads on the game thread at the streamer's BeginPlay; the PNG writers skip when it is not loaded |
| W3 | The playa (us-primm-nv) fails the view check: no building in view | Primm run above: I-15 across Ivanpah Dry Lake has no building near it, as the real place | tools | open: the view check should accept an empty desert view |

## 4.0.0 (2026-12-16)

`scripts\drive-robot.ps1` on 5aa87658, and the same test in the packaged 3.1.0 and 4.0.0.

| # | Bug | Repro | Owner | Status |
|---|---|---|---|---|
| F1 | The 1965 Mustang spins in junction turns at 70 % trigger | `junction20_trig70` and `junction30_trig70`: rear slip 55 and 58 deg; the packaged 3.1.0 does the same | cars | open; the car is not in the picker |
| F2 | The 1965 Mustang's full-lock 70 % launch slides further than in 3.1.0 | `launch_turn_trig70`: largest rear tyre slip angle 44 deg, 15 deg in the packaged 3.1.0 | cars | open |
| F3 | The lowered Miata's full-lock 70 % launch is at the limit | `launch_turn_trig70`: rear slip 15.6 deg (limit 15); the result varies between runs, and 3.1.0 slid more | cars | open |
| F4 | Four stalls of 0.2 to 0.6 s on the first High drive from a new install folder | Iowa town, packaged game; none on two repeats. Likely shaders being built (not proven) | engine | open |

## 4.1.0 (2026-12-16)

| # | Bug | Repro | Owner | Status |
|---|---|---|---|---|
| G1 | Force feedback clips: the steering force in a hard turn is above the full-scale torque | `OSDS.Vehicle` steering-force test: 2.3 times `osds.Wheel.MaxTorqueNm` (2.5 N m) on the Miata, 4.6 times on the Porsche | cars | curve verified in SteeringTorque and WheelCurve, hardware check pending |
| G2 | Smooth roads (PR 243) can stop the car dead | Las Vegas test road: 2 of 5 drives stopped at 248 m with the change, 0 of 5 on 4.0.0; not repeated in 8 logged drives, cause unknown | world | left out of 4.1.0 |
| G3 | The car meets a steep face of the road tile's mesh | same road, about 383 m: 5 of 8 logged drives with the change of G2; not measured on 4.0.0 | world | open |
| G4 | The Miata's cabin is pale at night | issue 226 | look | open |
| G5 | Two grass tufts stand on the road near Doraville, GA | `OSDS.World` RoadClear, recorded place | world | open |
| G6 | Near grass cost 1.5 ms p95 at High in a town of lawns | `iowa-town`: 20.2-20.8 ms without grass, 21.7-22.1 with; 4.0.0 20.2-20.3 | world | 60 % of the tufts below Ultra |
| G7 | Dark gaps in the ground beside the road in Chicago | about 41.909, -87.618 going south; the same in 4.0.0 | world | open |
| G8 | Far mountains plain grey on a first visit | the photo service took 2.5-4.3 s, the limit was 3.6 s; also in 4.0.0 | world | fixed in 4.1.0: 12 s, asked again, sharp photos after |
| G9 | Sky or dark shows between the near land and the far hills | Colorado, SR 82; the far land is up to 46 m off; also in 4.0.0 | world | fixed in 4.1.0: the far land hangs down 150 m at the edge |
| G10 | Race car steering wheels sat tilted on their column | 1.5-4.2 degrees on the four rectangular wheels | cars | fixed in 4.1.0 |

## 4.1 checks, December 17

- **Physics, open.** On the dry test pad the lowered Miata reached 15.6° peak rear slip in launch_turn_trig70 against the 15° target. The non-selectable 1965 Mustang exceeded the same target at junction20_trig70 and junction30_trig70. Keep the original video and telemetry tests.
- **World, fixed for complete surveys.** A provider cooldown previously blocked tiles even when USGS covered all required heights. Verified with five cached tiles in offline mode. Partial coverage can still require a second provider.
- **Graphics, open.** Slow forest frames under laptop power constraints. Final US 129 High run passed at 1080p. Wet asphalt can look too similar to dry in daylight.

## 4.2 checks, December 19

- **Physics, open, as in 4.1.** Drive robot: the lowered Miata reached 15.7 deg of rear slip in launch_turn_trig70 (target 15); the non-selectable 1965 Mustang spun in junction20_trig70 and junction30_trig70.
- **Traffic, open.** Near Welch, WV one traffic car stood still on the road for the whole drive.
- **Racing, fixed.** The ghost car was drawn wrong and froze the race at the finish line; the first skid froze the game.
- **World, fixed.** Houses mapped a little too far out stood in the lane. Walls shone like wet paint.
- **Sound, fixed.** The stock car at 4500 rpm was a little louder than the limit (peak 0.66 against 0.65).
- **Test, fixed.** `OSDS.World.BuildingTops` counted the plain band under a flat roof as a row of cut windows.
- **World, fixed.** Every stop sign stood at a height counted from sea level, so inland ones sank into the ground. Signs, lamps and mailboxes now share one rule for the ground they stand on (`OSDS.World.StandingGround`).
- **Traffic, fixed.** Cars could enter a one-way part of a road against its direction, and only turning cars looked ahead for others. The soak test now counts cars going the wrong way (0).
- **Traffic, fixed.** A car could vanish in a junction where its street becomes one-way against it, wait almost for ever to turn onto a busy road, or stop broadside in the road it was crossing.
- **Roads, fixed.** A road that cuts a map tile's corner dipped in the middle: a 29 % ramp on a 12 % hill in rural Maine (44.179, -70.303) (`OSDS.World.CornerStubGrade`).
- **Saved places, fixed.** The large ground photographs and the sharpened pictures did not count toward the space limit. Both do now.
