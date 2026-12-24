# Building OSDS from source (Unreal Engine)

## In short

- This page is for developers: how to build, run, test and package OSDS from source on Windows.
- You need **Unreal Engine 5.8.4**, **Visual Studio 2022 Build Tools** (17.14 or newer, C++ game workload, .NET Framework 4.8 SDK) and [Bun](https://bun.com/) for the map helper.
- **Build:** run `Build.bat OSDSEditor Win64 Development` on `OSDS.uproject` with `-WaitMutex` ([Build and launch](#build-and-launch)).
- **Play from source:** start `UnrealEditor.exe OSDS.uproject -game` ([Drive it](#drive-it)). It starts on the bundled Ocean Drive, Miami Beach, with no network.
- **Test:** `powershell -ExecutionPolicy Bypass -File scripts\check.ps1` runs every test headless; `-Tier fast` is under 2 minutes ([Automation tests](#automation-tests)).
- **Package:** `scripts\package.ps1` makes a Windows build; `scripts\release.ps1` makes a full release with installer ([A Windows package](#a-windows-package)).
- **Before you say it works:** drive it, capture it and look at the pictures ([How to test](#how-to-test)).
- Paths such as `D:\osds` and `D:\sc\lane1` are the project's own PC; use your own checkout path.

**On this page:** [Prerequisites](#windows-prerequisites) · [Build and launch](#build-and-launch) · [Several sessions on one PC](#several-claude-code-sessions-on-one-pc) · [A Windows package](#a-windows-package) · [Automation tests](#automation-tests) · [Drive the real place](#drive-the-real-place) · [Car turntable captures](#car-turntable-captures) · [Lighting lab](#lighting-lab-captures-and-frame-timing) · [Claude Code and the editor](#connecting-claude-code-to-the-editor-mcp) · [Drive it](#drive-it) · [How to test](#how-to-test) · [All tests](#all-tests-and-the-shell-self-test)

## About the engine version

The Unreal client is a native C++ project in `OSDS.uproject`. The local engine install currently resolves to Unreal Engine 5.8.4, changelist 58902052 (`++UE5+Release-5.8`). The `.uproject` association is `5.8`; use the pinned 5.8.4 launcher build for this checkout.

## Windows prerequisites

- Install the Unreal Engine 5.8.4 version selected by the Epic Games Launcher.
- Install a compatible C++ toolchain. Epic's [UE 5.8 release notes](https://dev.epicgames.com/documentation/unreal-engine/unreal-engine-5-8-release-notes?lang=en-US) list Visual Studio 2022 17.14 or newer, MSVC 14.38 minimum (14.50 recommended), and Windows SDK 10.0.22621.0 minimum (10.0.26100.0 recommended). Visual Studio 2026 is the recommended IDE for general development; see Epic's [hardware and software specifications](https://dev.epicgames.com/documentation/unreal-engine/hardware-and-software-specifications-for-unreal-engine).
- Include the native game/C++ workload, MSVC x64/x86 tools, and the .NET Framework 4.8 SDK/target pack. On this machine, Visual Studio Build Tools 2022 17.14.44 is installed with MSVC 14.44.35207, Windows SDK 10.0.26100.0, and the .NET Framework 4.8 SDK/target pack.

The current machine has the required compiler and SDKs. The Unreal Editor target has built successfully with this toolchain.

## Build and launch

From a Visual Studio Developer PowerShell or a shell with the compiler environment configured:

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Build\BatchFiles\Build.bat' OSDSEditor Win64 Development -Project='D:\osds\OSDS.uproject' -WaitMutex -FromMsBuild
```

After the editor target builds, open `D:\osds\OSDS.uproject` in Unreal Editor 5.8.4.

## Several Claude Code sessions on one PC

Several Claude Code sessions can work on OSDS at once on one PC. These rules keep them from breaking each other's builds and runs:

- **One checkout or worktree per session.** `D:\osds` is the main checkout: the editor, MCP sessions and play tests run there. Code work goes in the lane worktrees `D:\sc\lane1`, `D:\sc\lane2` and `D:\sc\lane3` (`git worktree add D:\sc\lane1 -b <branch> origin/main`). Each worktree has its own `Binaries/`, `Intermediate/` and `Saved/`, so a build in one does not touch another; the first build in a new worktree is a full build. Reuse a lane for the next task (`git switch -c <branch> origin/main`) instead of making a new worktree.
- **Builds queue.** `Build.bat ... -WaitMutex` (as in `scripts\check.ps1`) waits for another Unreal Build Tool run instead of failing.
- **One GPU editor at a time.** `scripts\editor.ps1`, the captures, the view check and play-test builds take a PC-wide lock (`Global\OSDSEditor` in `scripts\EditorLock.ps1`, a named mutex that Windows frees when its process ends). They use the GPU, and the editor serves MCP on port 8000. Open the editor with `powershell -ExecutionPolicy Bypass -File scripts\editor.ps1` (extra arguments go to the editor).
- **Test runs share slots.** `scripts\check.ps1` does not wait for that lock. Its test editor runs with `-nullrhi` and `-DisablePlugins=ModelContextProtocol`, so it uses neither the GPU nor port 8000. It also skips the editor's start-up call to Unreal Build Tool (`UE_SKIP_UBT_SDK_SETUP=1`), which waits while another checkout builds; that wait held one test start for 84 s. It takes one of up to 3 headless slots (`Global\OsdsHeadless0` to `2`, one mutex each). The number of slots is `-Slots`, else `OSDS_TEST_SLOTS`, else (free RAM in GB minus 8) divided by 6.5, and at least 2 when 20 GB or more is free. One full test editor peaks at about 6 GB; this laptop has 32 GB and 8 cores. Two full checks from two worktrees ran side by side and both passed in about 8 minutes, where one after the other they would take 16, plus the queue.
- **Everything a script starts ends.** `scripts\check.ps1` stops its test editor after `-TimeoutMinutes` (default 20) and fails. `scripts\editor.ps1 -TimeoutMinutes N` does the same for a game run (0, the default, means no limit, for an interactive editor); `scripts\drive-robot.ps1` passes 15. Both stop only the process tree they started.
- **No crash windows.** `scripts\editor.ps1` adds `-unattended` to every `-game` run. A crash then ends the game and the crash reporter quits by itself, instead of a dialog that holds the lock until someone clicks it.
- **Stale runs.** `scripts\watchdog.ps1` lists Unreal editors, OSDS games and crash reporters older than `-MaxMinutes` (default 30) or whose starter is gone, with process id, age, folder and command line. It changes nothing unless you add `-Stop`, which stops only the listed processes. Look at the list first: an editor left open on purpose is old too.
- **Disk hygiene.** `scripts\clean-lane.ps1` lists old test runs (it keeps the newest 3 of each run folder), old logs and, with `-Package` and `-Build`, package outputs and build caches of one checkout, with their size. It changes nothing unless you add `-Apply`. It stops when something of that checkout runs. See "Hygiene" in [docs/team/dev-loop.md](team/dev-loop.md).
- **Who may stop hung runs.** The project owner allowed it on 2026-11-13: threads may run `scripts\watchdog.ps1 -Stop` on this PC to stop hung OSDS games and crash reporters. Run it without `-Stop` first and read the list. Stop only the hung or orphaned UnrealEditor, OSDS and CrashReportClient processes it lists. Never schedule it to run by itself. During a release or pre-flight run, stop a process only when you know that process id is hung.
- **The view check takes the lock once.** `scripts\viewcheck.ps1` holds the GPU lock for all its cases. Taken once per case, it queued three times and waited about 30 minutes on a busy PC.
- **Where the time goes.** Every `scripts\check.ps1` run adds a line to `Saved\CheckTimes.csv`: lock wait, build, test seconds, the test editor's peak memory and the result.
- **Live Coding is off** (`Config/DefaultEditorPerProjectUserSettings.ini`), because an open editor with Live Coding blocks `Build.bat` for every checkout. Rebuild and restart the editor instead.

Build the `OSDS` game target the same way when you need `-game` runs or a package. If any Unreal Editor with Live Coding is running on the machine (for any project), UnrealBuildTool refuses with "Unable to build while Live Coding is active"; add `-NoHotReloadFromIDE` to build a different checkout (a worktree) without closing it.

## A Windows package

```powershell
powershell -ExecutionPolicy Bypass -File scripts\package.ps1
```

It saves the generated materials, runs `BuildCookRun` for Win64 Development (`-Configuration Shipping` for a release), and copies in what the game reads from disk instead of its .pak: `data\`, `Content\Vehicles\CarPresentation.json`, `Content\Vehicle\Calibration\` and `tools\atlas.exe` when present. Run `Saved\Package\Windows\OSDS.exe`. A packaged game starts on the bundled Miami Beach streets without `-OsdsWorld` (`-OsdsNoWorld` opens it empty); `-OsdsStart=lat,lon` still needs the atlas helper.

For a release: `-Configuration Shipping -Zip` writes `Saved\Package\OSDS-<ProjectVersion>-windows-x64.zip` (the game at the top, with `LICENSE.txt`, `DATA-SOURCES.md`, `CONTROLS.md`, `licenses/` and a `CREDITS.txt` built from the car profiles; no debug symbols; only the car models a profile uses). `-NoBuild` redoes only the copying and the zip. A Shipping game keeps its logs, settings and captures in `%LOCALAPPDATA%\OSDS\Saved`. For a full release (installer, checksums, smoke test) run `scripts\release.ps1` and follow [release/RELEASE-CHECKLIST.md](release/RELEASE-CHECKLIST.md).

### Play-test builds

`scripts\playtest.ps1` makes a play-test build of the latest `main` without touching any other checkout: it fetches `origin`, puts the worktree `D:\sc\playtest` on `origin/main` (`-Ref` builds something else), runs `scripts\package.ps1 -Zip` there under the PC-wide editor lock, starts the packaged game headless with `-OsdsShellSelfTest` as a smoke test, and copies the zip to `D:\OSDS-playtests` (`-OutDir`) as `OSDS-<version>-<date>-<commit>.zip` with a `-NOTES.txt` beside it: the smoke-test result and the commits since the previous play-test build. It keeps the newest five (`-Keep`) and publishes nothing. Exit code 0 only when the smoke test passed.

## Automation tests

Run them with `scripts\check.ps1`. There are two tiers:

- `-Tier fast` skips the slow tests and takes under 2 minutes. Use it while you work.
- `-Tier full`, the default, runs every test (about 8 minutes). Run it before a merge.

The slow tests are the ones tagged `[Slow]` in `Config\Tests\Tags.ini`, one line per test. Unreal reads that file itself, and the fast tier uses Unreal's tag filter (`Automation SetTagFilter NOT Slow`). A test that is not in the list runs in both tiers, so a new test is in the fast tier until someone lists it.

`scripts\check.ps1` skips the build when no file under `Source\` and no `.uproject` changed since the last good build of that checkout (`Saved\CheckBuild.stamp`). `-ForceBuild` builds anyway; `-NoBuild` never builds.

By hand, headless:

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe' 'D:\osds\OSDS.uproject' `
  -ExecCmds="Automation RunTests OSDS.Vehicle;Quit" -unattended -nopause -nullrhi -nosplash -nosound -log -stdout `
  -testexit="Automation Test Queue Empty"
```

The exit code is 0 when every test passed; results are in `Saved/Logs/OSDS.log` (`Test Completed. Result={...}`). Several filters can be joined with `+` (`OSDS.Vehicle.CarTrack+OSDS.Vehicle.LiftOff`).

### Vehicle tests

| Test | What it checks | Time |
|---|---|---|
| `OSDS.Vehicle.Units.*` | The SI/Unreal boundary: lengths, forces, torques, inertia, angles, road-test units, Godot-to-Unreal axes, mounts and centre of mass against Godot's | instant |
| `OSDS.Vehicle.Model.*` | Suspension preload, spring and anti-roll rates (CarSuspension.gd's formula), tyre force signs, relaxation, friction circle, locked wheels, engine curve, differential bias, the automatic's reverse inhibitor, the manual gearbox's refusals | instant |
| `OSDS.Vehicle.Chaos.ForceIntegration` | A known SI force and torque through the physics-thread boundary integrate as F/m and τ/I, once per fixed step | 1 s |
| `OSDS.Vehicle.Chaos.BodyProperties` | The Chaos body carries the car's mass, centre of mass, inertia and collision box, with inertia conditioning off | 1 s |
| `OSDS.Vehicle.Chaos.BodyOwnership` | The vehicle keeps stepping its body when the physics state is recreated mid-drive (no stale particle), and the car's mass properties stay in force when the game thread recomputes them | 4 s |
| `OSDS.Vehicle.Chaos.FixedStepConfig` | Physics ticks asynchronously at the vehicle's 1/360 s | instant |
| `OSDS.Vehicle.CarTrack.<car>` | 0–60 mph, 70–0 mph and the 300 ft skidpad against the car file's targets and `docs/cars.md` bands | 6–10 s |
| `OSDS.Vehicle.LiftOff.<car>` | Lift-off and trail-brake stability on a 40 m circle at 0.3, 0.5, 0.7 g; never reverse while rolling forward | 10 s |
| `OSDS.Vehicle.StaticLoad.<car>` | Tyre loads carry the weight with the file's front share, level, at the static suspension length | 2 s |
| `OSDS.Vehicle.Convergence.<car>` | CarTrack at 60 (Godot's scheme), 120, 240, 360 and 720 Hz; 360 Hz must be converged | 40 s |
| `OSDS.Vehicle.Determinism` | Two identical launches end bit for bit identical | 5 s |
| `OSDS.Vehicle.Interface` | The driving-shell interface with threaded physics: throttle, steering, brakes, manual gearbox, handbrake, reset | 15 s |

The whole `OSDS.Vehicle` suite takes about 2.5 minutes on the i9-10885H. Set `OSDS_BENCH_TRACE=1` to log the launch (`LAUNCHTRACE`), the stop (`BRAKETRACE`) and the skidpad (`SKIDTRACE`) every quarter or half second, and `OSDS_CALIBRATION_DIR=<folder>` to load experimental calibration overlays from another folder instead of `Content/Vehicle/Calibration` (development builds only).

`scripts\check.ps1 -CVars osds.Steer.CatchTaper=0` runs the tests with a console variable at another value than it ships with (several: separated by commas). `OSDS.Vehicle.InputSweep.<car>` names the CatchTaper value in its `INPUTSWEEP <car> total` line. `OSDS.Vehicle.LiftOff.<car>` steers the rack itself, not through the player's shaper, so CatchTaper cannot change it; the sweep's `lift` runs do go through the shaper.

### World and atlas tests

`OSDS.Atlas.*` and `OSDS.World.*` (table in `docs/unreal-architecture.md`, real-world streaming). `OSDS.World.*` builds all 24 bundled tiles and takes about two minutes.

### Race track tests and switches

A banked oval's one racing surface is bundled in `data/tracks/surfaces.json`, so a tile build reads no ground and no network for it. After changing a track's loop, width or banking in `data/tracks/tracks.json`, or the fit in `OsdsTracks::FitSurface` (bump `SurfaceFitVersion`), write it again (`OSDS.World.Tracks.BundledSurfaces` fails until you do). From PowerShell, with the map helper and the network:

```powershell
$env:OSDS_BAKE_SURFACES = '1'; powershell -ExecutionPolicy Bypass -File scripts\check.ps1 -Filter OSDS.Network.Tracks.BakeSurfaces -NoViewCheck -TimeoutMinutes 90
```

`OSDS_BAKE_SURFACES=kansas,iowa` rewrites only those tracks. `OSDS.Network.Tracks.SmoothFromStart` and `StartResolves` also need the map helper; without one they are reported as skipped. All of these are environment variables, read by development builds and tests:

| Variable | Effect |
|---|---|
| `OSDS_TRACK_SURFACE=0` | Banked ovals keep their ribbons' own heights (no shared surface), for A/B drives. |
| `OSDS_SEAM_GRADE=0` | A Seam meets the neighbour's height only, not its grade, for A/B drives. |
| `OSDS_SURFACE_DUMP=1` | While baking, logs the surface profile at every loop vertex. |
| `OSDS_ALL_TRACKS=1` or `=indianapolis,phoenix` | `SmoothFromStart` checks every track in `data/tracks` (about 30 s each), or those named, instead of its six. |
| `OSDS_NO_CONTRACTS=1` | `SmoothFromStart` builds every tile without its neighbours' seam contracts, as tiles built at the same time are. |
| `OSDS_SURFACE_AT=lat,lon,radius` | `SmoothFromStart` prints the top of every colliding layer on a 1 m grid round that point, and the ribbon stations there. |
| `OSDS_KINK_RANGE=30,110` | `SmoothFromStart` prints that stretch of the driving line (sample numbers) whatever its curvature. |
| `OSDS_WAVE_DUMP=1` | `SmoothFromStart` prints the ribbon round each track's worst wave, every 4 m. |

More launch flags for development: `-OsdsAerialGround` puts grass where the aerial photograph shows it; `-OsdsEdgeProfiles` makes the pre-flight log the cross-section at the largest road-edge lip; `-OsdsLandscapeMaskedFallback` cuts the regional terrain round the streamed tiles with a mask instead of in its geometry; `-OsdsLandscapeNoRayTracing` hides the regional terrain from ray tracing.

### Rain, tire effects and the sounds round them (4.3)

Each is on at 1 and off at 0, unless the table says otherwise.

| Console variable | What it does |
| --- | --- |
| `osds.Weather.RainSky` | Rain brings an overcast, dimmer sky. `-OsdsCloud` and `-OsdsVisibilityKm` still win over it; `OSDS.Env.Weather` sets exactly what you type. |
| `osds.Weather.RainSoaked` | Where it already rains when you arrive, the road starts soaked. |
| `osds.Weather.WetWithoutLive` | Rain wets the road, ground and walls also with `-OsdsNoLive` and in unattended drives. |
| `osds.Physics.WetLikeSeen` | Tire grip falls as fast as the road visibly darkens. |
| `osds.Update.InGame` | 1 (default): the menu can download, check and install a new version when the player asks. 0: it only opens the release page. |
| `osds.Race.SafeReset` | 1 (default): a reset in a race waits for a gap (the player up to 8 s, a race car up to 4 s) and uses the inside edge. 0: straight back on the racing line. |
| `osds.Race.ResultsStay` | 1 (default): a race's results stay until the player opens the choices (race again, change race, free drive); after that they are in the menu's Race row. 0: they go after 30 s. Bot drives always use 30 s. |
| `osds.Start.Report` | 1 (default): when the loading screen goes and when a drive ends, `START REPORT` lines in the log say what the start waited for, which part was last and for how long alone, and the longest freeze of each phase (loading, covered, driving) with its cause. `-OsdsFreezeReport=<file>` writes the same as JSON, in the packaged game too, which has no log. |
| `osds.Start.FreezeLog` | 1 (default): a frame over 50 ms says its cause: when in the frame the time went and which packages were loaded on the game thread, in the `HITCH` line, `preflight.json` and the start report. 0: the `HITCH` line of 4.3 alone; the start report then has lengths without causes. |
| `osds.Start.HonestBar` | 1 (default): the loading bar counts only what the car waits for. 0: every tile that stands, as in 4.3. |
| `osds.Loading.Look` | 1 (default): the loading screen of 4.4: the place's name, six steps counted from what the workers have done ("Roads" is the asphalt, kerbs and sidewalks; their paint counts under "Trees", the last part of a tile), a dial with the real roads as they are read, and driving tips with the player's own keys. 0: the bar of 4.3. |
| `osds.Loading.Motion` | -1 (default): nothing moves on that screen when Windows' animation effects are off or Head motion is 0. 0: never. 1: always. The loading game moves only when it is played. |
| `osds.Start.CoverFilm` | 1 (default): the loading picture covers the film cameras' views too. 0: they show the world while it is built, as in 4.3. |
| `osds.Start.InstallMs` | 20 (default, estimate): milliseconds a frame for putting tiles in behind the loading screen, their props in parts. 0: 6 ms and each tile's props all at once, as in 4.3. |
| `osds.Start.TreeSteps` | 1 (default): the near tree models load off the game thread and are built one a frame, and the start waits for them, 10 s at most. 0: all in one frame, as in 4.3. |
| `osds.Start.WarmSignals` | 1 (default): the traffic signals' models load behind the loading screen. 0: in the frame that places the car, as in 4.3. |
| `osds.Hud.MessageQueue` | 1 (default): race messages wait their turn. 0: the newest replaces the last. |
| `osds.Race.CarDataPlan` | 1 (default): race drivers, the racing line on the ground, braking helpers and medal times are planned from the car's own tires, downforce, brakes and power, on a line that uses the whole width. 0: the plan before 4.3. Read when a line is made: at the start of a race, or a new track. |
| `osds.Race.DriverFeel` | 1 (default): race drivers feel their brakes fade (they press harder and brake earlier; without ABS they start each stop with a light foot and ease off a locked wheel) and steer in as far as their own front tires still answer. 0: they count on cool brakes, with one steering limit for every car. Read when a driver gets its car. |
| `osds.Race.PassAnySpeed` | 1 (default): race cars follow close enough to pass at any speed, look for room along the track and share the track with a car alongside, each on its own side of it; the log counts passes for the place (`RACE PASS`; lapping is `RACE LAPPING`). 0: the rule before 4.3. |
| `osds.Race.PaceLane` | 1 (default): behind the pace car each race car plans its speed for the bends of its own lane, gently, and brakes with the car ahead. Where a corner is tighter than a car can turn, all lanes swing out together by up to 1 m. 0: the racing line's speed in every lane, as in 4.3. The lanes are made at the start of a race. |
| `osds.Race.StartWaveOff` | 1 (default): a crash on the pace lap brings the yellow flag and one more pace lap, two at most; the crashed cars start at the back (`RACE start waved off` in the log). 0: as in 4.3, the green falls all the same. |
| `osds.Race.CautionCare` | 1 (default): before a two by two restart the line stays single file until every car is in its place, a car drops back only for the cars of its own lane, and a second caution soon after a green has a pace car. 0: as in 4.3. |
| `osds.Race.CoolDown` | 1 (default): after the flag the race cars slow down, drive one lap at the inside edge and leave out of sight (`RACE ... leaves the track` in the log); the results keep them. 0: as in 4.3, they drive on for good. |
| `osds.Race.Fuel` | 1 (default): in a race a car with under a tenth of its fuel is filled up as it drives, as there are no pit stops. 0: it runs dry and stops. |
| `osds.Hud.RaceWhy` | 1 (default): under a caution the race card says why, and in about how many laps the green flag comes. 0: only what to do. |
| `osds.Race.SeeTrouble` | 1 (default): race cars see a spun or stopped car from as far as they need to stop and go round it, under a yellow too (`RACE AVOID` in the log). In line behind the pace car, and after a red flag, a slow car counts only once it has been slow for some seconds. 0: as in 4.3, from 80 m. |
| `osds.Race.SpinCare` | 1 (default): a race driver who has lost the car brakes hard, then turns round once no car comes (`RACE SPIN` in the log). 0: as in 4.3. |
| `osds.Race.SafeRejoin` | 1 (default): a race car on the grass drives gently and comes back at the edge when no car comes. 0: as in 4.3, straight back to the line. |
| `osds.Race.SteadyHands` | 1 (default): a race driver's wander stays on the track and stops beside another car. 0: as in 4.3. |
| `osds.Race.Untangle` | 1 (default): two race cars that hang on each other brake; the upper one is put back after 2 s, or up to 4 s later when cars are coming. 0: as in 4.3. |
| `osds.Race.SmallMistakes` | 1 (default): with no car near, a Rookie about every 40 s and an Amateur about every 90 s runs up to 0.9 m wide in a bend and waits with the throttle. 0: never. Needs `osds.Race.SteadyHands`. |
| `osds.Race.SideDraft` | 1 (default): a car with its nose beside another's rear quarter slows that car and pulls at it. 0: as in 4.3. |
| `osds.Race.TrackLights` | 1 (default): an oval's night race runs under floodlights, and stock cars and open-wheel cars have no lamps on there. 0: only the cars' own low beams, as in 4.3. |
| `osds.Vehicle.BodyAir`, `osds.Vehicle.SolidAxle`, `osds.Vehicle.RaceLinks`, `osds.Vehicle.AxleTyres`, `osds.Vehicle.LaunchFoot` | 1 (default) each: drag above the centre of mass (the height is an estimate) and side wind on a sliding body; a live rear axle; the race cars' roll centres, anti-dive and anti-squat; front and rear tires of different widths; a foot that eases off the gas while the rear tires spin off the line. 0: as in 4.3. The stock car's launch goes back only with `SolidAxle 0` and `LaunchFoot 0` together: the axle alone makes it slower. |
| `osds.Vehicle.RaceBrakes` | 2 (default): a race car without ABS has at least the brake share at the front that its weight has there at the tyres' limit, so its rear tyres never lock first. 1: only `race_brake_front_share`, as in 4.4. Read when a car is loaded: change it, then pick the car again. 0: as in 4.3. |
| `osds.Vehicle.Puddles` | 1 (default): the tyres feel the puddles a soaked road shows (`OsdsPuddles`): drag on that wheel, a splash, aquaplaning by speed, depth and tread. 0: only the even film, as in 4.4. |
| `osds.Race.WetDrivers` | Race drivers plan for the rain that is on the road at the start. |
| `osds.Fx.TyreSpray`, `osds.Fx.TyreSmoke`, `osds.Fx.Dust` | Spray, smoke and dust behind the tires of every near car. `TyreSpray` is also the splash in lakes and streams and the drips after it. |
| `osds.Fx.TyreRange` (120 m), `osds.Fx.TyreCars` (8), `osds.Fx.TyrePuffs` (480), `osds.Fx.TyreCoverage` (1.25 screens) | Their budget: how far, how many cars, how many puffs, how much of the screen. |
| `osds.Audio.PassBy` | Other cars are heard on their tires and in the air. |
| `osds.Audio.WetRoad` | A wet road hisses, and tires squeal less on it. |
| `osds.Audio.BurnoutSqueal` | A wheel that spins while the car stands squeals. |
| `osds.Audio.Nature` | Birds by day, crickets, katydids and frogs on warm nights, and wind in the leaves, by place, season and weather. The World volume covers it. |
| `osds.Track.Card` | Race tracks read their Track card. Off: the rules only. This and the rows below take effect in tiles built afterwards. |
| `osds.World.People` (0, off since 4.4; 1 on; `-OsdsNoPeople`) | People on busy sidewalks, in the front rows of mapped stands and behind track fences (`AOsdsPeople`, files from `scripts/people/pack.py`): at most 40 on streets (32 of them walking) and 110 at a track, to 120 m, 16 with the near model. Numbers follow the hour, fewer in rain, none over 7.6 mm/h. No collision. |
| `osds.People.FarShadows` | 1 (default): the nearest far people cast a shadow too (to 60 m, 32 at most). 0: only the near ones, as in 4.4. |
| `osds.Life.Brain` (1), `osds.Life.Report` (0; 1: a log line every 5 s) | The minds of people, cows and dogs (`AOsdsLife`, rules in `World/OsdsBeingBrain.h`, free ground from `OsdsBeingRooms`): they look, step back, walk off, run and return. Only those near the car think, about 10 times a second. Animals need `M_OsdsAnimal` from `OsdsBuildWorldMaterials`; without it they stand. 0: animals stand and are solid, people fade when a car comes near. |
| `osds.Track.Stands` (1; 2: the old blocks), `osds.Track.Crowd` (0.75) | Mapped grandstands, each run of one swept as one mesh (tiers, dark concourses, white fascia, suite glass, press level) with the crowd painted seat by seat on its rake in its own material; how full they are (0: empty stands). |
| `osds.Track.Mapped` (1; 0: also by rule) | A venue only from what is mapped: no sheds taken for garages, no rails, run-off beds or pit-lane trucks by rule, no stand by the start where none is mapped, no roadside odds and ends. |
| `osds.Track.Garages`, `osds.Track.Paddock` | Garages with doors; team trucks behind them or beside the pit lane. |
| `osds.Track.RubberLook`, `osds.Track.Paint` | Draw rubber from the racing line's grip map (off by default). Track paint adds chequers, grid and pit boxes. |
| `osds.Track.Dress` | Place portable toilets behind mapped stands and small props within mapped camping areas. |
| `osds.World.Medians` | A raised, kerbed median between the two one-way halves of a divided town street, 0.6 to 15 m wide, planted from 2.5 m, in new tiles: 1 (default), 0 two flush edges and the bare ground between. It is raised with `osds.World.SeamWeb` (the default) too, since 4.4: planted where the map or the photograph shows green, else paved. |
| `osds.World.Crossings` | Where two roads cross in plan, one goes over, one under, or they join, and a bridge too low over a road is raised, in new tiles: 1 (default), 0 by height alone, as in 4.3. See [the rule](reference/seam-web.md#roads-that-cross-over-under-or-join). |
| `osds.World.DividedParking` | No parking lane, stall ticks or parked cars on the median side of a divided road, in new tiles: 1 (default), 0 on both sides of each half, as on any one-way street. |
| `osds.World.RampMouths` | The ground at an underground garage's ramp between the two halves of a street is level with them (the game builds no tunnels): 1 (default), 0 the elevation model's open dip. A cut over 2.5 m deep, a motorway or water between the streets is left alone. Needs a helper that sends `ramp_mouths`; read with the tile. |
| `osds.World.SaveTiles` | Finished tiles are kept in `Saved/WorldCache` and read on the next visit: 1 (default), 0 always build. Off by itself in tests, checks, captures and unattended drives, so those always measure a build; `-OsdsSavedTiles` turns it on there. A tile line in the log says `saved=1` when the tile was read. |
| `osds.World.RealWater` | Water you can see into, in new tiles: 1 on (default since 4.4; its cost is not timed yet), 0 the painted sheet. A mesh of its own per tile (`OsdsRealWater`), drawn with the engine's single layer water; `r.Water.SingleLayer.*` per preset is in `Config/DefaultScalability.ini`. `osds.World.RealWater.Wake` 0: no rings from the car. Its material is `M_OsdsRealWater`; a package without it draws the old way. |
| `osds.World.ThinFade` | Fence mesh, fence cables and overhead wires fade to an even veil when thinner than a pixel, in new tiles (#287): 1 (default), 0 the old thin geometry. A low fence's mesh fades out over the 30 m before its posts stop (160 m), a catch fence's before 220 m, both times `r.ViewDistanceScale`. Its material is `M_OsdsThin`; a package without it draws the old way. |
| `osds.Track.Walls` (2: mapped only), `osds.Track.Fences`, `osds.Track.FenceMesh` | Walls and rails along the mapped lines, rails by rule elsewhere; mapped fences; wire in the ovals' catch fence. |
| `osds.Track.WallByLap` | An oval's outside wall and catch fence: 1 (default) one unbroken line along the lap, open only where a mapped road goes out through it; 0 the older way, cut and carried on at tile edges. |
| `osds.Track.Ground`, `osds.Track.Parking`, `osds.Track.Camping` | Mown infield and lawns; rows of parked cars; motorhomes and trailers. |
| `osds.Track.RunOff` (2: mapped only), `osds.Track.ExitKerbs`, `osds.Track.Clear` | Gravel and paved run-off; curbs outside corner exits; nothing but barriers within 18 m of the racing surface. |
| `osds.Track.WholeKerbs`, `osds.Track.WallFeet` (new tiles) | Curbs without gaps between the blocks; mapped walls lifted clear of the rises in the ground along them. 1 (default) on, 0 as in 4.3 |
| `osds.World.SeamGround` (new tiles) | 1: the ground on a tile's edge is held down beside a race track that crosses it. 0 (default): its natural height, as in 4.3. Off because two tiles built at the same time can come out apart, which opens a crack; the `seams with` log lines give the gap (`ground apart by`) |

`OSDS.Live.Wet <0..1>` and `-OsdsLiveWet=` force the road water for the look, the grip and the spray together.

## Drive the real place

A plain `-game` launch drives the streamed world (see "Drive it" below). The world stream's own preview captures start from the command line (`docs/unreal-architecture.md`, real-world streaming):

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe' 'D:\osds\OSDS.uproject' /Engine/Maps/Entry -game -windowed -ResX=1600 -ResY=900 -OsdsWorld
```

`-OsdsWorld` streams the bundled Miami Beach tiles (no network). `-OsdsStart=lat,lon` starts elsewhere and needs the atlas helper (`tools/atlas.exe`, or Bun with `helper/atlas.mjs`; see `docs/building.md`). `-OsdsPreview=ocean,collins,aerial,top,seam,drop` adds a sun and sky when the map has none, writes those captures to `Saved/Screenshots/OSDS/` and quits; add `-ExecCmds="scalability 4"` for the highest settings.

Set `OSDS_MAP_OFFLINE=1` in the process environment before starting the game or atlas helper to revisit a place using the atlas source cache. The helper uses saved inputs even after their online expiry. If a required input is missing, it reports the cache key. For a game run without live feeds, also pass `-OsdsNoLive`. Use the same `OSDS_MAP_CACHE` directory as the original drive if you used a custom cache.

Every material is defined in code. The editor always builds them from the code; a cooked build loads saved copies instead. After changing a material, save them all again (exit code 0 when every one saved) and commit `Content/World/Materials`, `Content/Vehicles/Materials` and `Content/Vehicle/Materials`:

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe' 'D:\osds\OSDS.uproject' -run=OsdsBuildWorldMaterials
```
While any Unreal Editor with Live Coding is open (on any project of this engine install), UnrealBuildTool refuses to build ("Unable to build while Live Coding is active"). Add `-NoHotReloadFromIDE` to build a second checkout or worktree anyway; do not use it to rebuild the module the open editor has loaded.

The `OSDS` game target builds the same way (`Build.bat OSDS Win64 Development ...`). The commandlet saves the eight world layers, the three car masters, the dashboard clock, the mirror glass, the rain on the glass and the low-beam light function (`OSDS.SaveCarMaterials` in the editor still saves only the car masters).

## Car presentation tests

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe' 'D:\osds\OSDS.uproject' -ExecCmds="Automation RunTests OSDS.Presentation;Quit" -unattended -nopause -nullrhi -nosplash -log -testexit="Automation Test Queue Empty"
```

Results are in `Saved/Logs/OSDS.log`. Add `-OsdsRigDebug` to log every steering-wheel candidate the car rig rejects.

## Player cars

A player can add a car without changing the game's files. Each car is one folder in `<Saved>/PlayerCars` (in a package `OSDS/Saved/PlayerCars`), or in the folder given with `-OsdsPlayerCars=<dir>`. The folder name is the car id:

```
PlayerCars/
  my_e46/
    car.json            a Car file in the data/cars format; its "id" is "my_e46"
    presentation.json   one presentation profile (the format of a "cars" entry in Content/Vehicles/CarPresentation.json);
                        "model" is the glTF file name in this folder
    body.glb            the model (wheel nodes wheel_fl, wheel_fr, wheel_rl, wheel_rr), with its .bin and images if any
```

The car shows in the picker when its Car file sets `"drivable": true`; start it with `-OsdsCar=my_e46`. A car of `data/cars` with the same id always wins.

The safe-load check (`OsdsPlayerCars::Check`) runs before the game reads a player car, and refuses the car when any rule fails. The log line `PLAYERCAR FAIL id=.. problems=..` names each problem.

- The id holds only letters, digits, `_` and `-` (at most 64), and is the `id` in `car.json`.
- The folder holds only data files (json, glb, gltf, bin, png, jpg, jpeg, txt, md): at most 64 files and 512 MB, a JSON file at most 1 MB, the model at most 256 MB and 2,000,000 triangles (estimates, about 4 x the largest model the game ships).
- No string in `car.json` or `presentation.json` points out of the folder: no `../`, drive (`C:\`), rooted path or `file:` URI. Web links are fine.
- `model` is a `.glb` or `.gltf` file inside the folder.
- The glTF loader refuses a buffer or image URI that leaves the model's folder, for every model. Images stored in a `.glb` are written once to `Saved/Cache/GltfImages`.

Tests: `OSDS.Vehicle.PlayerCars` (a good car loads; each way out of the folder is refused).

## Car turntable captures

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe' 'D:\osds\OSDS.uproject' '/Engine/Maps/Entry?game=/Script/OSDS.OsdsTurntableGameMode' -game -windowed -ResX=1600 -ResY=900 -OsdsTurntable=nb1999,mustang65,porsche992
```

`-OsdsTurntable=all` takes every car in `Content/Vehicles/CarPresentation.json`; `-OsdsTurntableOut=DIR` changes the output folder (default `Saved/Screenshots/Turntable`); `-OsdsTurntableStay` keeps the game open afterwards. The first run of a car builds its meshes (the NB's Nanite body takes about 30 s once, then comes from the DDC). Each car gives 13 PNGs and a section of `report.txt`. In a running game the console command `OSDS.Turntable [ids|all] [dir]` does the same. See [unreal-architecture.md](unreal-architecture.md) for how the cars are built.
The `OSDS` game target builds the same way (`Build.bat OSDS Win64 Development …`). With the installed engine, Unreal Build Tool refuses to build while any editor has a Live Coding session open ("Unable to build while Live Coding is active"), even an editor on another checkout, because the Live Coding lock is named after the shared `UnrealEditor.exe`. A build of a separate checkout (a worktree) can pass `-NoHotReloadFromIDE` to skip that check; never use it on the checkout the open editor is running.

## Running one test group

Automation tests are named `OSDS.<Area>.<Test>` and run headless:

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe' 'D:\osds\OSDS.uproject' -ExecCmds="Automation RunTests OSDS.Environment;Quit" -unattended -nopause -nullrhi -nosplash -log -stdout -testexit="Automation Test Queue Empty"
```

Results are in the output and in `Saved/Logs/OSDS.log` (`Test Completed. Result={Success}`).

## Lighting lab captures and frame timing

The lighting lab ([unreal-architecture.md](unreal-architecture.md#lighting-lab)) runs in a game window from the editor build. Captures at Miami Beach at noon and 17:30 EDT, then quit:

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe' 'D:\osds\OSDS.uproject' /Engine/Maps/Entry -game -windowed -ResX=1600 -ResY=900 -nosplash -unattended `
  -OsdsLab -OsdsLat=25.7781 -OsdsLon=-80.1312 `
  -OsdsLabShots=noon@2025-04-24T17:19:00Z,late@2025-04-24T21:30:00Z -OsdsLabViews=street,props -OsdsLabCapturePresets=ultra `
  -OsdsLabOut=D:\captures -OsdsLabQuit '-ExecCmds="DisableAllScreenMessages"'
```

Frame timing per preset at 1080p (use `-fullscreen -ResX=1920 -ResY=1080`, vsync off, and nothing else using the GPU): replace the shot arguments with `-OsdsUtc=2025-04-24T17:19:00Z -OsdsLabPerf=low,medium,high,ultra -OsdsLabPerfSeconds=12` and add `r.VSync 0,t.MaxFPS 0` to `-ExecCmds`. Each window logs a `OsdsPerf:` line and appends `Saved/Profiling/OsdsPerf.csv` (its last two columns are the longest frame and the hitches, frames over 50 ms; a file with the older header moves to `OsdsPerf-old.csv`). For a pass-by-pass GPU breakdown run `r.ProfileGPU.ShowUI 0` and `ProfileGPU` (the lab accepts console commands after `#` in a shot, with `~` for spaces and `|` between commands); the tree is printed under `LogRHI`.

## DLSS Super Resolution (RTX GPUs)

`Source/OsdsUpscaler` plugs NVIDIA's DLSS Super Resolution into the engine's third-party temporal upscaler interface (`UE::Renderer::Private::ITemporalUpscaler`) through the NGX SDK that ships inside the Streamline SDK. Where DLSS cannot run (an AMD or Intel GPU, a driver without it, no DLL, a Direct3D 11 renderer, or a failed feature) the engine's TSR upscales exactly as before.

- **Fetch the SDK** (not in git; read `licenses/NVIDIA DLSS.txt` first): `powershell -ExecutionPolicy Bypass -File scripts\fetch-dlss.ps1`. It copies the headers, `nvsdk_ngx_d.lib` and the signed `nvngx_dlss.dll` (310.9.16, from the Streamline v2.14.16 release, SHA-256 checked) into `ThirdParty\DLSS`. Then rebuild (`scripts\check.ps1 -Tier fast -ForceBuild`). Without it the module builds empty.
- **Presets:** `FOsdsGraphics::Spec(...).DlssScreenPercentage` (High: 58 %, DLSS's Balanced mode; the frame guard may take it down to 50 %, Performance) and `DlssPreset` (K, a transformer model). Other presets keep TSR. `Apply` sets `osds.Upscaler` (`dlss` or `tsr`), `osds.DLSS.Preset`, the screen percentage, and no sharpening for DLSS.
- **Console and launch:** `osds.Upscaler dlss|tsr`, `osds.DLSS.Preset E|F|J|K|L|M` (E, F: convolutional; J, K, L, M: transformer), `-OsdsUpscaler=tsr` (DLSS is not started and presets keep their TSR resolutions: the "before" of an A/B). The perf line shows `upscaler="DLSS preset K"` or `"TSR (why)"`. NGX writes its log to `Saved\NGX`.
- **Frame generation (AMD FSR, `Plugins/FSR`, MIT):** `osds.Graphics.FrameGen 0|1` (off by default; also Settings > Frame generation, saved as `frame_gen`), `-OsdsFrameGen=0|1` at the start. It runs after TSR or DLSS (FSR's own upscaler is a separate choice, Settings > Upscaler; TSR is the default). On at the start, it also picks FSR's paced swap chain (`r.FidelityFX.FI.OverrideSwapChainDX12`, read-only, so a mid-run switch-on is unpaced until a restart). While it is on, the `osds.FrameCap` cap halves in real frames. Reflex (`osds.Reflex`) stays its own switch and works with it. `-OsdsPresentStats` logs `PRESENT STATS shown=.. real=..` every 5 s (DXGI frame statistics; made-up frames count).
- **Inputs:** HDR scene colour before tonemap and UI, reversed-Z depth, motion vectors at render size built by `Shaders/OsdsDlssMotionVectors.usf` (the engine's velocity where something moved, else the camera's reprojection from depth), the engine's jitter and pre-exposure, auto exposure. Only the player's view uses it (the mirror captures keep their own anti-aliasing). Frame generation is not used (RTX 20).
- **A/B of the upscaler:** `-OsdsDriveAB=FILE -OsdsDriveABPreset=high` runs the variants on that preset (for example `dlssK50=r.ScreenPercentage 50;osds.Upscaler dlss;osds.DLSS.Preset K;r.Tonemapper.Sharpen 0`), with `-OsdsPerfCmds="r.DynamicRes.OperationMode 0"` for a fixed resolution (the frame guard otherwise sits at its floor at 28 W).
- **Packages never carry DLSS** (Owner decision 2026-12-12): every non-editor target builds with `OSDS_WITH_DLSS=0` and stages nothing from `ThirdParty\DLSS`, so a release has no NVIDIA code, DLL or marks and upscales with TSR. A player who wants DLSS fetches the SDK and runs the editor build with `-game`. See `licenses/NVIDIA DLSS.txt`, "Release rule".

## Connecting Claude Code to the editor (MCP)

The project enables Epic's `ModelContextProtocol` and `AllToolsets` editor plugins, so Claude Code can drive a running Unreal Editor through Epic's `unreal-engine-skills-for-claude-code` plugin. It is in the `claude-plugins-official` marketplace; install it with `/plugin install unreal-engine-skills-for-claude-code@claude-plugins-official`. Its start hook needs Git Bash on `PATH`. `.mcp.json` also lists `blender` ([blender-mcp](https://github.com/ahujasid/blender-mcp), started with `uvx blender-mcp`) for the Blender car pipeline in `authoring/cars/`; it needs `uv` and the blender-mcp add-on running in Blender, and Claude Code asks before it uses either server. `.mcp.json` points Claude Code at `http://127.0.0.1:8000/mcp`. To have the editor start the MCP server on launch, add this to your own `Saved/Config/WindowsEditor/EditorPerProjectUserSettings.ini` (per user, not in git). Otherwise, run `ModelContextProtocol.StartServer` in the editor console:

```ini
[/Script/ModelContextProtocolEngine.ModelContextProtocolSettings]
bAutoStartServer=True
ServerPortNumber=8000
ServerUrlPath=/mcp
```

The server listens on localhost only, but any program running as the same user can reach it, and its tools can run Python inside the editor. Commit your work before a long MCP-driven session.
The UE 5.8.4 installation includes Epic's `ModelContextProtocol` and `AllToolsets` plugins. Their project entries are present but disabled until the local editor connection is explicitly enabled. Once enabled, follow the per-user MCP setup in the installed `unreal-mcp` skill and verify it with a read-only editor call before using mutation tools.

If an Unreal Editor with Live Coding is already open on another checkout of OSDS (it holds one engine-wide mutex for `UnrealEditor.exe`), add `-NoHotReloadFromIDE` to the build command. That skips only Unreal Build Tool's Live Coding guard; it is safe when the open editor loads a different checkout's binaries.

Build the `OSDS` game target the same way (replace `OSDSEditor` with `OSDS`) when you need a packaged-style executable; uncooked `-game` runs below use the editor binaries.

## Drive it

Build the `OSDSEditor` target, then:

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe' 'D:\osds\OSDS.uproject' -game -windowed -ResX=1600 -ResY=900
```

The game starts at the offline Miami Beach start: it builds the nine tiles around Ocean Drive from the bundled data (about 15 s, "Building Ocean Drive, Miami Beach · n of 9 tiles"), then puts you in the 2001 roadster in Ocean Drive's lane, in the driver's seat, at the time on your computer's clock (owner decision, 22 December 2026; Settings > Time of day changes it, [controls.md](reference/controls.md)). Scripts, films, robots and tests keep the 10:00 local solar time start in summer: any launch with `-unattended`, `-nullrhi`, `-ExecCmds` or an `-Osds` option that is not in the players' list in `OsdsTimeOfDay.cpp`. A new option is fixed until it is added there. `-OsdsRealTime` is the real time at the place. Leave out `-windowed -ResX=1600 -ResY=900` for full screen.

Controls follow [controls.md](controls.md): on an Xbox pad, right trigger to accelerate, left trigger to brake, left stick to steer, Y camera, right-stick click manual gearbox, RB / LB shift, View recover, X HUD, Menu pause menu; on the keyboard W/S/A/D, C camera, T manual, E/Q shift, R recover, F2 HUD, F6 lens, L lamps.

Options:

| Argument | Effect |
|---|---|
| `-OsdsCar=mustang65` | Another car from `data/cars/` (`nb2001`, the default; `nb1999`, `mustang65`, `porsche992`) |
| `-OsdsUtc=2026-11-11T16:00:00Z` | Fix the clock (11:00 in Miami Beach) instead of the start time |
| `-OsdsTime=sunset` | Start at a time of Settings > Time of day: `mine`, `place`, `morning`, `noon`, `sunset`, `night` or an hour `0` to `23`. `-OsdsUtc` and `-OsdsRealTime` win over it |
| `-OsdsPhysicsView` | The physics view for this run (key P; `osds.Hud.Physics`): the load, grip, limit and slip of each tyre, the air forces and the total force, drawn over the car. `=2` keeps the legend |
| `-OsdsWorldBuild=S` | Films, editor binaries: the place appears layer by layer, one every S seconds of the film (`osds.World.BuildLayers`) |
| `-OsdsFilmRealTime` | Films: the clock of the wall, not the fixed 60 fps step the film camera sets once the car moves |
| `-OsdsHelpers=2` | Turn helpers at a track for this run: 0 none, 1 the corner card, 2 the card and the racing line |
| `-OsdsRace=3` | A race at the track (level 1 Rookie to 5 Ace) once the car stands on loaded ground for 3 s |
| `-OsdsRaceBot` | With `-OsdsRace`: an Ace driver drives the player's car on the racing line, at race pace (track test drives) |
| `-OsdsRaceCars=N` | Race cars against the player (0-11) |
| `-OsdsRaceRepeat=N` `-OsdsQuickRace=bristol-ten` | The race robot (`scripts/race-robot.ps1`, with `-OsdsRaceBot`): runs a race of `data/racing/quick.json` N times in a row from the start screen's own call, writes one `RACEROBOT` line for each (minutes, cars, finishers, stuck, off, frame time) and quits |
| `-OsdsStartBoxAt=N` | Test drives: the track's start box N metres past the line (negative: behind it) instead of 60 m behind it (`osds.Track.StartBoxAtM`; `osds.Track.StartBox 0` removes the box) |
| `-OsdsPreflightStopAtM=N` | Review and pre-flight drives: the driver brakes to a stop N metres into the drive and stays there (the start box's test) |
| `-OsdsTrackMenuPick=race` or `hotlap` | Review and pre-flight drives: 3 s after the track menu first opens, the drive chooses that row itself |
| `-OsdsNoUpdateCheck` | Do not ask for the latest release at launch (the game asks once, with one request to the project's public releases page and a 5 s time limit; the Settings row Check for updates, `OSDS_MAP_OFFLINE=1`, unattended runs and tests also skip it) |
| `-OsdsLatestVersion=4.1.0` | Not in the shipped game. Take this as the latest release without the network, to see the update's screens. Update now is acted out: nothing is downloaded or started |
| `-OsdsCloud=0.2` `-OsdsVisibilityKm=8` `-OsdsRain` `-OsdsRainMm=4` `-OsdsHumidity=95` `-OsdsWindMs=8` | A chosen sky for tests, in place of the live weather: cloud 0 to 1, rain (mm an hour), humidity (%), wind (m/s). Any of them but `-OsdsRainMm` (it goes with `-OsdsRain`) turns the live weather off |
| `-OsdsLiveWind=8` | This wind (m/s) on top of any weather, live or chosen: plants, water, mist, clouds, rain, and the push of the wind on the car |
| `-OsdsView=2` | Start in another view: 0 driver, 1 hood, 2 near chase, 3 far chase, 4 scenic, 5 drone (for captures) |
| `-OsdsPlayerViews` | Pre-flight drives: far chase, drone, then driver's seat, each timed by itself |
| `-OsdsLiveRecord=<folder>` `-OsdsLiveReplay=<folder>` | Use live answers saved in a folder: record also reads and saves the missing ones, replay sends no live request |
| `-OsdsRealTime` | The real time at the place (the sun and moon where they are right now) |
| `-OsdsGraphics=ultra` | Graphics preset (`low`, `medium`, `high`, `ultra`; default chosen from the GPU: High on the RTX 2070 Super Max-Q) |
| `-OsdsStartRoad=<name>` | Start on another named road near the start |
| `-OsdsMapShots=<folder>` `-OsdsMapShotsTag=<name>` | Map-names review (`scripts/map-shots.ps1`): the round map at zoom 0 to 4 from the chase view and the driver's seat, one picture each, with the names' cost and the frame time with and without them logged as `MAPSHOT` lines; quits itself |
| console `osds.Hud.MapLabels 0` / `osds.Hud.RoadName 0` | Turn off the street, route and place names on the round map / the current-road plate above the speed (both on by default) |
| `-OsdsStart=lat,lon` | Start somewhere else on the nearest public road (needs the atlas helper, see [building.md](building.md)) |
| `-OsdsNoWorld` | Drive the loaded map instead (its player start), as before the world stream |

The defaults live in `Config/DefaultGame.ini` under `[/Script/OSDS.OsdsGameMode]` (`VehiclePawnClass`, `StartCarId`, `StartRoad`); see [unreal-architecture.md](unreal-architecture.md#the-drive-integration).

### Drive captures

Broken pavement edges (worn, ragged road edges drawn in shading) are on by default; `-OsdsNoEdgeBreak` draws the old straight, opaque road for an A/B. It is read when the materials are built from code, so it has no effect in a packaged game.

Rounded, worn building corners and the plinth at the wall's foot are on by default; `-OsdsNoBuildingEdges` builds the walls with sharp corners and no plinth for an A/B. The plinth is geometry and goes everywhere; the corner shading is read when the materials are built from code, so in a packaged game it follows the setting the materials were saved with.

`-OsdsDriveCapture` photographs the drive and quits: the parked car from the driver's seat, from the chase camera and from straight above the road, then the car driving off (seat and chase, with the HUD). Highest settings, daylight:

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe' 'D:\osds\OSDS.uproject' -game -windowed -ResX=1600 -ResY=900 -nosplash -unattended `
  -OsdsDriveCapture -OsdsUtc=2026-11-11T16:00:00Z -OsdsGraphics=ultra
```

Pictures go to `Saved/Screenshots/OSDS/Drive/` (`-OsdsDriveCaptureOut=DIR` changes it), with one `SHOT` line per picture in the log; the whole run takes about a minute. Leave out `-OsdsUtc` to photograph the morning start, or add `-OsdsRealTime` for the real time of day.

Street furniture models (hydrants, benches, bins, bollards, utility cabinets, curbside mailboxes) are on by default; `-OsdsFurnitureModels=0` (the console variable `osds.World.FurnitureModels`) builds the code versions instead, for an A/B. A model that is missing or fails its checks falls back to its code version by itself. `-OsdsRealismPerf=<seconds>` with `-OsdsRealismPose` measures the frame and GPU time at each pose for that long after its photograph (`LogOsdsPerf`, label `realism_<name>`).

Realism score: `-OsdsRealismPose=name,lat,lon,heading,hfov` (several joined with `+`) with `-OsdsDriveCapture` photographs the world from each pose instead of driving: the eye 1.65 m above the ground, the compass heading, the horizontal field of view, the player car hidden, as `realism-<name>.png`, then quits. `scripts\realism.ps1` runs it at the pose, time and size of each licensed photograph in `lab/realism/poses.json` and scores the captures with `lab/realism/score.py` (see [lab/realism/README.md](../lab/realism/README.md)).

Console variables: `osds.Rumble.Strength` (0..1), `osds.Camera.HeadMotion` (0..1), `osds.Lens.ScreenHeightCm` and `osds.Lens.ViewDistanceCm` for the true-to-screen lens. For look development: `osds.Lamps.BeamScale` multiplies the low beams (1 = the real 15 000 cd) and `osds.Lamps.Pattern 0` takes their cut-off pattern off; `osds.Lamps.EvenRoad 0` burns the first metres of road white again, as in 4.3; `osds.World.ParkedCars 0` leaves the parking stalls empty, `osds.Traffic.Cars N` sets the moving traffic (0: none), `osds.Cars.RichPaint 0` draws car paint as in 4.3 (no drops, no gathered dust), `osds.Rain.Glass 0` keeps rain off the glass (`osds.Rain.GlassQuality` 0 to 2 is set by the preset), `osds.Mirrors 0` turns the live mirrors off, `osds.Mirrors.CloudMatch 0` shows their street in full sun under clouds again, as in 4.3, and `osds.Mirrors.Interval` sets how often their capture runs (every third frame). They can be given at launch, for example `"-ExecCmds=osds.Lamps.BeamScale 6"` with `-OsdsDriveCapture`.

Driving tests: `-OsdsDriveTest` drives the car the way a person with a gamepad does, through the real input stack (stick dead zone, shaper, rack rates), and writes one CSV row per frame to `Saved/DriveTest/drive-test.csv` (`-OsdsDriveTestOut=FILE`): stick and pedals, rack, body velocity and yaw rate, and each tyre's load, slip angle, slip ratio, forces, grip use and ground normal. On the start road it drives a launch, a 50 km/h cruise, a lane change, a stick flick, a lift and a stop. `-OsdsDriveTestPad` instead puts a flat 4 km pad 60 m above the start and drives the limit manoeuvres there: turning launches and 20 and 30 km/h junction turns at full and 70 % trigger, a 50 km/h circle with a lift, a 50 km/h full-stick turn-in, braking in a turn from 70 km/h and an 80 km/h lane change. Each manoeuvre logs one `DRIVETEST` line with its peak rear-axle slip angle and yaw rate (`SPUN` past 15 degrees). Add `-ExecCmds="t.MaxFPS 15"` to test at a low frame rate, or `p.Chaos.StartVDRecording` to record the run for the Chaos Visual Debugger (`Saved/Profiling/ChaosVD-*.utrace`). `-OsdsDriveLog` records the same CSV while you drive yourself (to `Saved/DriveTest/drive-log-<time>.csv`, saved every 10 s and on exit; the `stick` column then holds the shaped rack angle in degrees).

Pad record and replay (`Gameplay/OsdsInputTape`, any build, Shipping included): `-OsdsRecordInput` (or `-OsdsRecordInput=FILE`) records the driver's controls from the moment the car is placed; F9 starts and stops a recording while you drive. Each rendered frame gives one row: time, the stick and triggers after their dead zones, the keys, full brake, handbrake, clutch, a racing wheel's rack angle and pedals, gear changes and the gearbox mode. The header gives the car and the start pose, with longitude and latitude, and the place of the drive (its title, street, longitude and latitude) with the world frame (origin tile and tile size). The tape goes to `Saved/DriveTest/input-<time>.csv` (or FILE) when the recording stops or the game ends. `-OsdsReplayInput=FILE` replays it:
1. It waits for the car and its tiles, as the drive robot does. When the car is more than 2 km from the tape's start, it travels to the tape's place (to the recorded start, on its nearest road) and waits for those tiles. A tape without a place (recorded before this) replays at the game's start, with a warning in the log. It logs `REPLAY START place=".." lat=.. lon=.. yaw=..` where it puts the car. `scripts\replay-compare.ps1` starts its games at the tape's start (`-OsdsStart`), so they do not load Ocean Drive first.
2. It drives the tape's car (`-OsdsReplayCar=<id>` for another one) from the tape's start at rest, or on the robot's test pad with `-OsdsReplayPad`.
3. It feeds the recorded controls through the same shaper and vehicle as a pad. The moving traffic is off, because traffic does not drive the same way twice (`-OsdsReplayTraffic` keeps it). A `-OsdsRecordInput` recording also turns traffic off (`-OsdsRecordTraffic` keeps it). An F9 recording keeps the traffic you drive in, writes `# traffic=on` in the tape and warns that its replay can take another path. Each recording also writes its own path as `<tape>-path.csv`, in the replay CSV's columns, so a replay can be compared with the drive it came from. While the replay settles before the tape starts, the handbrake holds the car (a car that rolls down a slope would start the tape moving). Each recording also writes `<tape>-steps.csv`: the controls the car's model took on every physics step (360 a second, after the shaper) and the gear it was in, written exactly. A replay that finds it feeds those steps to the car one for one on the physics thread, so the frame rate no longer matters: frames and physics steps do not line up at a free frame rate, and a frame-by-frame replay drifted apart after about 9 s. A 43 s keen robot drive on the Tail of the Dragon, recorded at a free frame rate, drove 356.8 m; its two step replays drove 358.5 m and 358.3 m and stayed within 1.7 m of the recorded path. `-OsdsReplayFrames` replays frame by frame instead (older tapes have no steps file): each replay frame then steps the game by the time its recorded frame took (`-OsdsReplayRealTime` replays at this PC's own pace), and a tape recorded and replayed with a fixed frame time (`-benchmark -fps=60`) stays within 1.9 m.
4. It writes `Saved/DriveTest/replay-<tape>.csv` (`-OsdsReplayOut=FILE`) with t, speed, yaw rate, body slip, the rear axle's slip angle, position, distance and gear.
5. It logs `REPLAY car=.. seconds=.. distance_m=.. lap_time_s=.. max_kph=.. mean_kph=.. max_yaw_dps=.. max_beta_deg=.. max_rear_slip_deg=..` and quits (`-OsdsKeepOpen` stays).

The lap time is the first return within 15 m of the start after more than 200 m (-1: none). A recording made with `-OsdsDriveTest -OsdsRecordInput` is a quick tape of the robot's street drive.

`scripts\replay-compare.ps1 -Tape FILE` runs one tape twice under `scripts\editor.ps1 -TimeoutMinutes` (default 15), offline on the bundled tiles with no moving traffic (`-Traffic` keeps it). Choose what differs:
- the build: `-RootA`, `-RootB`, two checkouts with built editor binaries;
- the car: `-CarA`, `-CarB`;
- the place: `-Pad` replays both on the test pad.

It prints the REPLAY measures of both runs side by side with B - A, the largest speed, yaw-rate and slip differences and when they happen, and keeps the logs and CSVs in `Saved\DriveTest\compare-<time>\`. The replay drives blind: in a game the frame times differ from run to run, so two replays of one build agree closely but not bit for bit. On the robot's 45 s street tape, two nb2001 runs gave 304.5 m and 303.1 m and the same 89.8 km/h top speed; one run took 3 minutes. The fast-tier test `OSDS.Drive.InputReplay` replays a 6 s synthetic tape twice on the bench at fixed physics steps and requires every sample to be identical. It also reads the tape format back and checks sample and hold.

The drive robot runs the pad manoeuvres as a regression check: `powershell -ExecutionPolicy Bypass -File scripts\drive-robot.ps1` (`-Cars nb2001,nb2001_lowered` by default, `-LowFps` adds a 15 fps run) takes the editor lock, drives each car, prints each manoeuvre's peak rear-axle slip and yaw rate, appends them with the commit to `Saved/DriveTest/history.csv`, and fails if a manoeuvre a real car drives through in control (part-trigger junction turns and launch, the 50 km/h circle and turn-in, the 80 km/h lane change) slips the rear past 15 degrees. It needs the editor binaries built. To run it every night, register a Windows task once (for example `schtasks /Create /TN "OSDS drive robot" /SC DAILY /ST 04:00 /TR "powershell -NoProfile -ExecutionPolicy Bypass -File D:\osds\scripts\drive-robot.ps1 -LowFps"`).

On the pad, the HUD shows an orange banner "DRIVE ROBOT · TEST PAD 60 m ABOVE <place> · NOT THE REAL ROAD" and does not show the place cards or the place name: the pad is not the real road. The tiles of the real place are 60 m below it.

The Brush (ADR 0012, `data/knowledge/brush.json`): `osds.Brush 0` paints no marks (and brings back the old road stamps and sill streaks; a tile built at 0 stays bare until it is built again), `osds.Brush.Density` (default 1, the sparse level; read when a tile is built), one switch per family, live: `osds.Brush.Road`, `.Walls`, `.Roofs`, `.Cliffs`, `.Ground`, `.Debris`, and `osds.Brush.Bumps 0` takes the potholes out of the tyres' ground. `osds.Brush.Debug 1` draws every mark solid in a colour of its rule. Each tile logs its marks, things, kilobytes and milliseconds (`LogOsdsBrush`). Its two materials are saved by `OsdsBuildWorldMaterials` like the others.

### Hot reload

A game run from the editor binaries (any development build; not Shipping, not automation runs; `-OsdsNoHotReload` turns it off) watches the files it reads and puts a save on about 1.5 s later, with "Reloaded <file>" on screen (`Gameplay/OsdsHotReload`, `UOsdsHotReloadSubsystem`). Nothing is rebuilt.

| File | What happens |
|---|---|
| `data/cars/<id>.json`, `Content/Vehicle/Calibration/<id>.json` (or the `OSDS_CALIBRATION_DIR` folder) | The car is loaded again; the car you drive is respawned where it stands, at rest, with your saved tuning (car physics is only read at spawn). Another car's file is kept for its next spawn. |
| `Content/Vehicles/CarPresentation.json` | The car is respawned in place with the new model. |
| `Saved/OSDS/preferences.json` | The seat (`seat_<car>`), the lens (`lens_v3`), the screen size and eye distance go on live. The game writes this file itself, so the message shows only when what you see changes. Checks and captures do not read it. |
| `Saved/OSDS/look.json` | Exposure and colour grade, live: an object of `OSDS.Env.Look` names and numbers, for example `{ "ExposureCompensation": 0.5, "Saturation": 0.95, "OpenStops": 1.5 }`. It is read at the start too. It is a scratch file for look development and is not packaged: put the values you keep in `AOsdsEnvironment`'s defaults. |

A file with an error is not put on: the screen says "Reload failed: <file>: <reason>" and the car drives on as it was. Test: `OSDS.Drive.HotReload` (fast tier) saves a calibration overlay next to a bench car and checks the new mass on the car, its movement model and its Chaos body.

### How to test

When to test:

- **After each change:** the fast tier, `powershell -ExecutionPolicy Bypass -File scripts\check.ps1 -Tier fast` (about 1.5 min, no game, no GPU).
- **Once per batch of related changes, before the merge to main:** the full check `scripts\check.ps1`, the pre-flight `scripts\preflight.ps1`, and `scripts\launch-review.ps1` for the places the batch touches (with `scripts\cockpit-review.ps1` when the cockpit changed). Look at the frames, write the verdicts in each `review.md`, and run `scripts\review-check.ps1` on the folders.
- **Once per version (the release candidate):** one full test of the candidate commit for all teams, `scripts\release-test.ps1`: the hero roads and random US places, all three cars, the cockpit test, the controller menus, at Ultra and the screen's own resolution. The rule is fast tests per change and one full release test per version; see [the team loop](team/dev-loop.md) and [the release test](team/release-test.md).
- **Controller menus:** `scripts\pad-review.ps1` (the automation test `OSDS.UI.PadNavigation`, headless) walks every menu page with pad keys only and fails on any control the pad cannot reach. Its report is `report.md` in its folder.
- **Picture and driving tests run at the top preset and the screen's own resolution** (1920x1080 on this PC; `Get-NativeResolution` in `scripts\ReviewLib.ps1`). A run below the top preset, below the screen's resolution, or below the preset's screen percentage is NOT VALID FOR SIGN-OFF.
- **One GPU test at a time on the PC:** the scripts queue on the GPU test lock and print who holds it and how long they have waited.

Two kinds of test, two ways to run them:

- **Logic and data** (rules, physics benches, file formats, the review rules): no game, no picture. `scripts\check.ps1` runs the `OSDS.*` automation tests in a headless editor (`-nullrhi`), in one of a few headless slots, next to other work.
- **Picture and driving** (what the player sees and feels): the real game, **off screen** (`-RenderOffScreen`: no window, no focus taken, the renderer, TSR, Lumen, auto exposure and motion blur still run, and the game's own 60 fps cap still paces it), **one at a time on the PC**. Every script that starts a game takes the GPU test lock `Global\OsdsGpuTest` and then the editor lock `Global\OSDSEditor` (`scripts\EditorLock.ps1`, `Enter-EditorLock -GpuTest`). A test waits in the queue (up to `-LockTimeoutMinutes`). Add `-ShowWindow` to see the game.

| Command | What it runs |
|---|---|
| `scripts\check.ps1` | build, automation tests, then the view check (off screen) |
| `scripts\launch-review.ps1 [-Road ..] [-RandomUS N -Seed S]` | the robot's drive with full evidence and a review sheet (off screen) |
| `scripts\cockpit-review.ps1 [-Cars ..]` | the cockpit steer test (off screen) |
| `scripts\preflight.ps1` | the 12 hero runs (off screen), UNREVIEWED until `scripts\review-check.ps1` |
| `scripts\viewcheck.ps1`, `scripts\drive-robot.ps1`, `scripts\replay-compare.ps1` | off screen; `-ShowWindow` to see |
| `scripts\editor.ps1 -game ...` | a game you watch (a window); it takes the GPU test lock too |

Unreal's own test tools, and what we use them for:

| Unreal tool | Used for now | Kept custom, and why |
|---|---|---|
| Automation Test Framework (`IMPLEMENT_SIMPLE_AUTOMATION_TEST`, `Automation RunTests`) | every `OSDS.*` test in `check.ps1` | - |
| `-nullrhi` | the headless automation tests | games need a picture: they run with `-RenderOffScreen` |
| `-RenderOffScreen` | every picture and driving test game | - |
| Functional tests and automation screenshot comparison (`FunctionalTesting`, `TakeAutomationScreenshot`, ground-truth frames, Session Frontend comparison) | not yet | the next step: approved reference frames for fixed poses (view check, cockpit poses per car, a fixed Dragon pose) with time, weather and traffic pinned. The cockpit test's own geometry and needle numbers stay: no Unreal tool measures them |
| Gauntlet (`RunUAT RunUnreal`) | not used | it needs a C# test node per test and starts its games outside our PC-wide locks; our launchers already give the lock, the time limit, the crash folder and the evidence. To look at again for runs on other PCs |

### Before you say it works

Numbers can pass while the picture is wrong. Before you say that a change works, launch the game, look at what it shows and write a verdict:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\launch-review.ps1 -Road ocean-drive -Car nb2001_lowered
```

(`-Road dragon`, `nebraska` or `big-sur`, or `-Start lat,lon -StartRoad name`; `-Seconds`, `-Graphics` (default `ultra`, the game's top preset), `-Name`, `-ExtraArgs`.) The robot drives for 60 s from the driver's seat. The game quits itself; a hang is stopped after 20 min. Everything goes into one folder, `Saved\Review\<yyyyMMdd-HHmm>-<commit>\<name>\`:

- `review\NNN-<t>s-<event>.png`: full-size frames at the start, every 5 s and at each event (a spin, a run-off, a hitch over 100 ms, a tile built, a pop-in, a jolt, a place card). Each has a `.json` sidecar: the true speed and engine speed next to what the needles show, the stick, the rack, the road wheels' drawn steer, the steering wheel's drawn angle, and the screen boxes of the close-ups.
- `review\crops\`: close-ups of the steering wheel, the instrument cluster, the mirrors and the windscreen, twice the size.
- `video.mp4` and `sheet.png` (10 frames a second and a contact sheet), `game.log`, `cmdline.txt`, `run.txt` (commit, exit code), `gpu.txt`, `preflight.json`, `review.json`, and `crash\` with the minidump and CrashContext when the game crashed. A crash or a hang still gives the folder, and the launch FAILs.
- `review.json` and `review.md` give the steering wheel as it is drawn: rim degrees per road-wheel degree, lock-to-lock turns (each next to the car data's), and the fastest rim motion. They also give the gauge errors (needle against the true value, while the speed is steady).
- `review.md`: the fault list (launch, place, glitches and flicker, pop-in, missing or floating objects, sky, road seams, gauges, steering wheel, car body and wheels, mirrors and windscreen, HUD, traffic, audio). The numbers fill the launch, gauge and audio verdicts.

Then open the frames and the crops, and for each TODO item write PASS, FAIL or N/A with the frame names, and your name after "Reviewed by". Check the sheet:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\review-check.ps1 Saved\Review\<folder>
```

It exits 0 only when every item has a verdict and none is FAIL. `scripts\preflight.ps1` makes the same evidence and a `review.md` for each of its runs, in `Saved\Review\<stamp>-<commit>-preflight\`. When its game checks pass, the index row says UNREVIEWED. `review-check.ps1` on that folder adds the PASS (or FAIL) row, and `scripts\playtest.ps1` builds only for a commit with a reviewed PASS. `scripts\viewcheck.ps1` and `scripts\drive-robot.ps1` also keep their evidence and a `review.md` under `Saved\Review\`.

#### Cockpit steer test

`launch-review.ps1` first runs the cockpit steer test (`-OsdsCockpitTest`; `-NoCockpit` leaves it out). For one car or all of them on their own:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\cockpit-review.ps1 -Cars nb2001_lowered,mustang65,porsche992
```

(no `-Cars`: every car in `data\cars`). With the car at rest in the driver's seat (Ocean Drive, offline, Ultra, traffic off), the stick goes to the centre, half lock and full lock both ways, and each pose is held for 2 s. At each pose the game reads, in the car's own frame, the transforms of the steering wheel, the dial faces, the needles and the body. It also takes two frames: as the driver sees it, and with the steering wheel hidden. It FAILs when:

- the dial faces or the body move more than 0.05 cm or turn more than 0.1 deg;
- a needle turns about another axis than its own, or turns more than 0.5 deg while the speed and rpm it shows do not change (the gauges turn with the steering);
- a gauge hangs on the wheel, or more than 2 % of the wheel mesh's vertices lie outside its rim;
- the wheel turns about another axis than its column (0.5 deg), its hub (the mesh's centre) moves more than 1 mm, or its rim is tilted more than 2 deg on the column (fitted from the mesh);
- the rim angle at full lock differs from the car data's (road-wheel lock x steering ratio) by more than 5 %, or the wheel turns the other way from the road wheels;
- more than 1 % of the cluster's pixels change by more than 25 of 255 between the centre and full lock, with the wheel hidden.

It writes `cockpit\<pose>.png`, `cockpit\<pose>-nowheel.png`, `cockpit\diff-full-left.png` and `diff-full-right.png` (the cluster's change, bright where it changed), `cockpit\cockpit.json` and one line `COCKPIT PASS|FAIL car=.. lock=.. ratio=.. lock_to_lock=.. ... reasons=..`. The review sheet's items "Cockpit: gauges fixed while steering" and "Steering wheel turns about its column" take their verdicts from it. Look at the frames before you call a fix done.

#### Random places

```powershell
powershell -ExecutionPolicy Bypass -File scripts\launch-review.ps1 -RandomUS 8 -Seed 4242
```

The game builds any place in the US as you drive, so the review must look at ordinary places too. `-RandomUS N` makes N launches, one per place type (desert, mountains, plains and farms, forest, coast, suburb, small town, dense city), each a 45 s drive with the Miata at Ultra from the driver's seat. The places come from `data\test-places.json` when it is there, else from three areas per type in `scripts\RandomPlaces.ps1`, where a point is picked and the game puts the car on the nearest road. The seed (printed, and in the folder's name) repeats the same places. Each run's sheet adds: missing ground or holes, climate colours, floating or sunk objects, trees and plants, buildings, roads, slow frames, load (the car placed more than 60 s after the start fails), and a start that fell back to Miami Beach. `random-us.md` gives a table with the place type, the point, the road the car stood on, the load time, the game's result, the frame p95 and a link to each sheet.

Real photographs next to the game's frames, where the licence allows:

- Wikimedia Commons (used): the geosearch API (`list=geosearch`, file namespace, up to 10 km round the point, the nearest first) and `prop=imageinfo` for the licence and the author; only Creative Commons and public-domain files are kept, as `photo.jpg` with `photo.txt` (title, author, licence, link, distance). Terms: the Wikimedia API etiquette (one request at a time, a User-Agent that names the client, thumbnails rather than originals); each photo's own licence applies.
- Mapillary (CC BY-SA 4.0): it needs a free API token. None is set on this PC, so it is not used.
- USGS / NAIP aerial images (public domain): only as a fall-back, not used yet.
- Google Street View: never (its terms forbid it).

### View check

The view check looks at what the player sees and tells if the world is there. `-OsdsViewCheck` (or `-OsdsViewCheck=<seconds>`, default 6) waits until the car is placed, the tiles round it are built and the shaders are compiled, then waits the given seconds. Then it:

1. Shoots a grid of 48 x 27 line traces from the player camera through the view, to 2 km, and ignores the player car. It sorts each hit: road (tile asphalt and concrete), building, ground (tile and regional terrain), tree, car (traffic and parked), props, other (any other actor, for example the test pad) and empty (sky). It counts the rays that point more than 1 degree below the horizon.
2. Takes a screenshot to `Saved/Screenshots/ViewCheck/<place>-<yyyymmdd-hhmmss>.png` and measures the lower 60 % of it: the luminance standard deviation, the mean absolute luminance gradient (edges) and the number of colour hue bins.
3. Writes one log line and a JSON file next to the screenshot:

```
VIEWCHECK PASS|FAIL place="..." road=..% building=..% ground=..% tree=..% car=..% props=..% other=..% empty=..% world=..% road_near=..m building_cells=.. edges=.. lumsd=.. hues=.. shot=<png> reason=<...>
```

The view fails when: less than 70 % of the rays below the horizon hit the real world (road, building, ground, tree, car, props); the map has roads round the car but no ray hits a road within 300 m; the place is built up (30 or more mapped buildings on the 9 tiles round the car) but no ray hits a building; the edges value is below 2.0 (a flat image); or there is no screenshot. The thresholds are in `OsdsViewCheckRules` (`Source/OSDS/Public/Gameplay/OsdsViewCheck.h`). `-OsdsViewCheckQuit` quits the game after the line.

`scripts\viewcheck.ps1` is the gate. It runs three offline cases on the bundled Miami Beach tiles at Ultra, 1280x720: `ocean-drive` (the bundled start, must pass), `collins-ave` (a second start on the bundled tiles, must pass) and `test-pad` (the drive robot's pad, must fail). A missing `VIEWCHECK` line fails the gate. `scripts\check.ps1` runs it after the automation tests (`-NoViewCheck` skips it). After each run, look at the screenshots: `Saved\ViewCheck\latest\` holds `<case>-<pass|fail>.png` with its `.json` and the game log, and `Saved\ViewCheck\<date-time>\` keeps the last 10 runs. A pass with a wrong picture (a wrong place, a black sky, a car in a wall) is a bug in the check: report it and tune the rules.

### Pre-flight check

The owner gets a play-test build only after it passes the pre-flight. `scripts\preflight.ps1` drives each hero road with each hero car (12 runs: Ocean Drive, US 129 Tail of the Dragon, Princeton Road gravel in Nebraska and CA-1 Big Sur, with the Miata `nb2001_lowered`, the Mini `mini15s` and the Porsche 911 `porsche992`). It runs one game at a time under the editor lock, at Ultra, 1280x720, at a fixed midday time (`-Utc`), without live feeds. Every game quits itself. The roads other than Ocean Drive need the map helper and the network.

In each game, `-OsdsPreflight` (`AOsdsPreflight`) waits for the start's `VIEWCHECK` line, then drives the road for 60 s (`-OsdsPreflightSeconds=N`) through the real input stack. It keeps to the right lane of the road ribbon under the car, near the road's speed limit, and slows for curves (3 m/s² sideways) and for cars ahead. It records the view at 10 frames a second. It measures and judges:

- **White sky:** of the frame pixels where a view ray hits nothing, the percent with a luminance of 245 or more. It fails above 25 %. The JSON also gives the environment's reference EV100.
- **Pop-in:** a tile built less than 150 m from the camera (fails at 1), or a car that appears or jumps more than 30 m inside 150 m, in front of the camera and in sight (fails above 2). Also frames where more than half of the picture (and more than 3 times the drive's median share) changes by more than 40 of 255 from the frame before, while the camera does not turn: a flash or an exposure jump (fails above 2).
- **Road seams:** the road surface under the car (the path the wheels ride), from the tile's own collision. A height step of more than 5 cm that the slope does not explain fails. So does a gap of less than 1.5 m with no road surface between road samples. A vertical jolt of the body above 8 m/s² within 8 m of a tile border also fails.
- **Stuck traffic:** a traffic car that stands for more than 20 s, and does not wait at a stop line or a stop.
- **Start and road:** the start fell back to another place (more than 3 km from the asked point), the car moved less than 200 m, or fewer than half of the frames were recorded.
- **Spin:** the rear axle's slip angle went past 15 deg above 5 m/s (the drive robot's SPUN line), or the car slid backwards faster than 2 m/s for more than 0.3 s (`spin-rear-slip-..deg-backwards-..s`).
- **Run-off:** the car was off the road surface for more than 1 s (`left-the-road-..s`), or its centre was more than 2 m past the paved edge of the road ribbon for more than 0.5 s (`ran-off-..m-past-the-edge-for-..s`).
- **Slow frames:** the 95th percentile frame time above 33.3 ms after 5 s of driving (`slow-frames-p95-..ms`, judged when at least 100 frames are timed).
- **Freezes:** any frame over 100 ms from the first moment the player can drive (`hitches-..-over-100ms`): the car is placed, the loading screen is gone and no editor shader compile runs. After the car is placed the loading screen stays until two frames in a row took less than 50 ms, at most 1.5 s (estimate), and the car stands on its brakes until then. The same wait runs when the start screen closes, because no world is drawn behind it; the pre-flight opens no start screen, so check that by hand with `-OsdsStartScreen` and Continue. Freezes behind the loading screen are not judged: `loading_hitches` and `loading_hitch_times` report them (`at_s` counts back from the moment the screen went; the last 40). Builds before 2026-12-22 counted from the placing frame itself. The wait for the start checks (`VIEWCHECK`, the cockpit test) counts too; only the frames in which a check itself traces or takes a picture are left out. The 5 s warm-up is no excuse here. `preflight.json` has the time of each of the first 40 in `hitch_times` (`at_s` is the drive second, below 0 before the robot drives off) and the number before drive second 5 in `hitches_in_warmup`. From 4.4 each freeze in both lists has a `cause`: the largest parts of that frame by name (`OsdsHitch`) and the packages it loaded on the game thread. The two `PREFLIGHT LONGEST FREEZE` lines in the log give the longest in the drive and the longest behind the loading screen. Both rules count the frames that the robot's own screenshots slow down. The robot opens its recorders in the last frame before second 0, so a freeze at 0.0 s can be the robot's own. Freeze counts, `worst_frame_ms` and `frames_over_50ms` from builds before 2026-12-21 left out the first 5 s and all the time before the drive: do not compare them with newer ones.
- **Missing photo scans:** a scan the game opens is not in `data/art/cc0` (`missing-scans-..`), or the game could not read a map of a wall or roof set (`scans-not-loaded-..`, the number of sets). The script also stops before the first drive. `scripts\package.ps1` stops before the cook. Get them with `scripts\fetch-cc0.ps1`, then `scripts\fetch-cc0.ps1 -Resolution 2k -Only ambientcg:Grass004`.
- **GPU power:** each drive folder keeps `gpu-power.json` with the enforced power limit at the start and the end, and `gpu-power.csv` with a sample every 5 s. A run under 90 % of the GPU's default limit, on battery, or with low clocks under load is marked `POWER-CAPPED, speed not comparable` in the report. It is marked `UNKNOWN` when a limit could not be read or fewer than 3 samples were taken during the run. This does not change PASS or FAIL. To keep a laptop at full power: plug in its own charger, choose the performance mode in the maker's tool, and check that `nvidia-smi --query-gpu=enforced.power.limit --format=csv` gives the normal limit (90 W on the project PC). A restart cleared a 30 W cap there, but only for a while.

Every run records the game's sound to `audio.wav` and launches with `-ini:Engine:[Audio]:UnfocusedVolumeMultiplier=1.0`, because the game mutes itself while its window is not in front. A run whose recording is silent (mean volume -70 dB or lower, or -inf) FAILs with `silent audio`; real drives measure about -28 to -31 dBFS mean (`<run>-sound.txt`).

Each FAIL reason is in the `PREFLIGHT` line, in `preflight.json`, in the report table (rear slip and backwards time, distance past the edge, frame p95 and hitches) and in the last column (`reasons`) of the index row. The negative test `scripts\preflight.ps1 -Roads dragon -Cars nb2001_lowered -ForceSpin` makes the robot pull full stick with the handbrake on for 2 s at speed (`-OsdsPreflightForceSpin`). Every run must FAIL with a spin: the script then prints `FORCED-SPIN TEST PASSED`, exits 0 and writes no index row.

The game writes `PREFLIGHT PASS|FAIL road=.. car=.. ... reasons=..` and `preflight.json`. The script encodes the frames to `<road>-<car>.mp4` with ffmpeg (free: `winget install Gyan.FFmpeg`) and makes a 4 x 3 contact sheet `<road>-<car>-sheet.png`. It writes `report.md` with a table and links, all in `Saved\Review\<date-time>-<commit>-preflight\`, and adds a row to the PC-wide index `%LOCALAPPDATA%\OSDS\preflight-index.csv`. Look at every contact sheet, and watch the videos of failed runs. Put real game bugs in `docs/release/bugs.md` with the run, the frame and a screenshot.

**Player mode (#285):** `scripts\preflight.ps1 -PlayerMode` (and `scripts\launch-review.ps1 -PlayerMode`) judges the picture that players see. It keeps the live world and the sharpened ground (AI detail) on, and drives two fifths of the time from far behind, two fifths from above and the last fifth from the seat (`-OsdsPlayerViews`). The pre-flight drives each case twice: once recorded, once without recording to time it. Every view has its own p95 and freezes in the report and in `views` of `preflight.json`; a view over 33.3 ms (`slow-frames-high-p95-..ms`) or with fewer than 100 timed frames (`view-high-timed-only-..-frames`) fails, so a drive needs 25 s or more. For the speed in `launch-review.ps1`, run it a second time with `-TimingOnly`.

The live answers are saved once in `%LOCALAPPDATA%\OSDS\live-answers\<set>`, one file for each feed, place and time, and used by every checkout. The recorded drive reads only the answers that are missing for its place (`-OsdsLiveRecord=<folder>`). The timed drive sends no live request (`-OsdsLiveReplay=<folder>`); a missing answer is a `LIVEANSWERS missing` line in `game.log`. A feed that answered, from a file or a service, is a `LIVEANSWERS have` line. Each drive without `LIVEANSWERS have weather` fails (`live-weather-not-answered`, or `live-weather-not-saved` in the timed drive), because its sky is not the one a player sees. A packaged game without a log cannot be checked for this, and `launch-review.ps1` says so. `-LiveSet winter` saves another set. Map tiles, aerial photographs and road records are not in the set: they come from the map cache, as in every drive.

`scripts\playtest.ps1` refuses to make a play-test zip unless the index has a passed pre-flight for the same commit. `-SkipPreflight` builds anyway and prints a warning.

Frame time on the drive: `-OsdsDrivePerf=medium,high,ultra` (with `-OsdsDriveCapture`, ideally `-fullscreen -ResX=1920 -ResY=1080`) waits for the car, then for each preset samples 10 s parked in the driver's seat and 10 s in the chase view, and logs one `OsdsPerf:` line each (also appended to `Saved/Profiling/OsdsPerf.csv`). `-OsdsDrivePerfProfile` adds a `ProfileGPU` pass breakdown after each window. In this capture mode, `-OsdsPerfCmds="r.X 1;r.Y 0"` runs the console commands after each sampled preset. Plain `-ExecCmds` runs before the preset can reset its settings. `-OsdsDriveAB=FILE` (with `-OsdsDriveCapture`) takes one variant per line, `name=r.X 1;r.Y 0`, and in one game, parked on the parking brake in the driver's seat at Ultra, saves `ab-<name>.png` and logs an `OsdsPerf: label=ab_<name>` line for each, putting the console variables back between variants.

For a development A/B drive, pass the full quoted value after the preset, for example `-ExtraArgs '-OsdsPerfCmds="r.Lumen.Visualize 5"'` in `scripts/preflight.ps1`. `-ExtraArgs` takes every argument the script does not know, so `-ExtraArgs -DPCVars=osds.Reflex=1` binds too, and so does a bare `-DPCVars=...` (a mistyped script option also lands there, so check the command line in `review.md`). The startup log records each requested and effective CVar value and priority. The review recorder pins dynamic resolution after startup by default. Add `-OsdsPlayerRes` alongside the override when deliberately testing dynamic resolution. Verify the diagnostic in the captured frames.

Lumen surface cache (#164): runtime-built meshes get Lumen mesh cards from their bounds (`OsdsTileBuilder::AddLumenCards`); without them hardware Lumen (High, Ultra) shades ray hits black. `-dpcvars=osds.Lumen.TileCardSlabs=0` starts a game without the tile cards, for a before/after. `r.Lumen.Visualize 5` shows coverage (pink missing, yellow culled). `ProceduralMeshComponent` meshes (bridge decks, guard rails, regional terrain, signals) cannot carry cards.

Signs cost (2026-11-12, this laptop, Ultra 1920x1080, Ocean Drive start, 159 signs on the 9 tiles): with signs 36.2-37.7 fps in the driver's seat and 45.2-48.0 in the chase view over four runs; with `-DPCVars=osds.World.Signs=0` 37.6-37.9 and 43.0-48.1 over two. GPU time is the same (24.8-25.7 ms); the difference is under 1 fps, inside the run-to-run spread. Set cvars that tiles read at install with `-DPCVars=`, not `-ExecCmds` (which runs after the first tiles are in).

Trees: `osds.Trees.One` 1 (default) draws every tree as one shape, our far crown, from the bumper to the far end, so it never changes on the way; below Ultra its near shadow comes from a copy that is drawn into the shadows only. 2 is the same with the older far crown (larger leaves, thin trunk, about half the triangles a broadleaf), to compare the cost. 0 brings back the near models and levels below; `osds.Trees.Models`, `Detail`, `WholeFade`, `StickyM` and `StickyOutM` only matter then. With 0, add `osds.Trees.Sticky 0` and `osds.Trees.WholeFade 0` for the trees of 4.3. Read at load, so set it with `-DPCVars=`. The shapes are `data/art/trees/crown-*-one.glb`, and `crown-leaf*-bare.glb` where broadleaves are bare (`-OsdsLeafOff=1` forces it) (`python lab/tree_crowns.py --one`). To count trees that pop in a drive: `python scripts/tree-pops.py Saved/Review/<run> --sheet pops.jpg` (needs numpy and OpenCV).

Wind and leaf light (`World/OsdsWind`): `osds.World.Wind` 1 (default) moves trees, shrubs, grass and palms by the live wind and gusts; tree shadows are those of the still tree, moved along the sunlight by as much as a gust can push the tree (the shadow falls on the same ground, and the leaves do not go dark behind it), so they stay in the virtual shadow map's cache. 2: tree shadows move too, which redraws their pages every frame. 0: the sway as before (it redrew them too). `osds.World.WindFar` (240 m on Ultra, down to half on Low) is where trees stand still. `osds.World.LeafLight` 1 (default) or 0. All three are live. `-OsdsLiveWind=8` sets the wind (m/s; gusts 1.6 times that). After a change to this HLSL run the `OsdsBuildWorldMaterials` commandlet (`package.ps1` does) and read its log for shader errors: tree leaf and bark (four), grass (two) and the foliage layer hold it. With tree materials saved before it, the trees keep the old sway.

Near trees (with `osds.Trees.One 0`) and guard rails from the CARLA art: `osds.Trees.Models` 0 none, 1 in place of the nearest level (about 16 m), 2 (default) of the two nearest (about 46 m); `osds.World.RailModels` 0 draws the plain beam. Both are read at load, so set them with `-DPCVars=`. `osds.Trees.Sticky` 1 (default) keeps the near and far tree together at every view distance setting (`r.ViewDistanceScale`), measures their change from a point that trails the camera by up to `osds.Trees.StickyM` (6 m), changes trees `osds.Trees.StickyOutM` (5 m) farther out, and leaves planted trees standing when a neighbour tile arrives; 0 as before; read at load. If the near trees cost too much in a forest, `osds.Trees.Detail` 0.3 brings their reach nearly back to 4.3's (0.5 is the default). After a change to the tree materials run the `OsdsBuildWorldMaterials` commandlet (`package.ps1` does). Without `Content/Carla` our own trees and beam are drawn.

Look A/B (#184): `-OsdsDriveAB` lines such as `sc07=osds.Look.ShadowContrast 0.7` compare shadow detail in one parked game; `OSDS.Env.Look WhiteBalanceK 6500` turns the camera's auto white balance off, and `-OsdsGrassDry=0` the dormant season.

Seat exposure facing the sun (#286): `scripts\seat-exposure.ps1` parks the car at the six places of `lab\look\seat-views.json` with the sun ahead and behind, takes the seat now and with each candidate, and prints the metered and final exposure and the share of road and sky over L* 85. The candidates are `osds.Look.SeatCloseStops` (0 default, 0.7 and 1.0 to try: how far over the grey card the seat's camera may close down by day) and `osds.Look.SeatBiasZero` (0 default, 1: no exposure compensation from the seat by day). Outside views do not read them. `-OsdsSunAt=ahead|behind` sets the time by the car's heading; `-OsdsDriveABSettle=20` waits for the slow eye; every capture logs an `EXPOSURE` line.

Night captures: the same command with `-OsdsUtc=2026-11-12T01:30:00Z` (20:30 in Miami Beach).

## All tests and the shell self-test

Automation tests are named `OSDS.<Area>.<Test>`. `scripts\check.ps1` builds and runs them all and exits 0 or 1 (see CONTRIBUTING.md); by hand, headless:

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe' 'D:\osds\OSDS.uproject' -ExecCmds="Automation RunTests OSDS;Quit" -unattended -nopause -nullrhi -nosplash -log -stdout -testexit="Automation Test Queue Empty"
```

Results are in `Saved/Logs/OSDS.log` (`Test Completed. Result={Success}` per test).

The driving shell also has an end-to-end check that injects stick, key and trigger events through the real Enhanced Input stack in a headless game and prints `OSDS SHELL SELF-TEST PASSED` or `FAILED` with the reason, then exits with 0 or 1:

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe' 'D:\osds\OSDS.uproject' -game -nullrhi -unattended -nopause -nosplash -OsdsShellSelfTest
```

Windowed captures for comparing against reality: add `-ExecCmds="Scalability 3" -OsdsShellCapture` to the windowed run above. A scripted drive (accelerate, corner, parking-brake slide and its catch, brake) saves six 1600 × 900 screenshots with the HUD to `Saved/Screenshots/WindowsEditor/` and logs speed, rack angle and its range each way, body slip, front-axle slip, chase swing and the four rumble levels at each, plus a 10 Hz trace of the slide, then quits.
