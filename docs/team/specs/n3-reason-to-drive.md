# N3 to N5: a reason to drive

Status: ready to build (2026-12-15). One builder, three steps in this order, one commit or more per step.

## What the player gets

1. The game opens on a start screen, not on a random road with no goal.
2. Every track lap can earn a bronze, silver or gold medal.
3. The game remembers the miles, places and medals.
4. A road trip gives a drive an end.

## Step 1: medals and logbook (rules first, no UI)

- **Medal times** come from the racing line's `FOsdsRacingLine::LapTimeS()` for that track and car. Gold is 1.08 x, silver 1.18 x, bronze 1.35 x the line's time. These are estimates; keep them as three named constants in one place.
- A medal needs a valid lap (the lap timer's own rule). If the line gives no time, the track has no medal and the menu says nothing about one.
- Derive medals from the stored best lap and the target; do not store the medal itself. A change to the factors then applies to old laps.
- The line's time depends on the car's tune. Use the stock car, so a stronger tune earns the medal faster and the target does not move.
- **Logbook** file: `logbook.json` beside `laps.json`, versioned, written as `FOsdsLapBook` writes (temporary file, then move; off in automation unless `OSDS_QA_PREFS_DIR` is set).
  - Distance driven in total and per car, time driven, US states visited, finished road trips.
  - Distance counts from the physics steps, only with the wheels on the ground and not for resets or teleports.
  - Save at most once every 30 s and on quit, off the game thread or well under 1 ms.
- Tests: `OSDS.Gameplay.Medals.RoundTrip`, `OSDS.Gameplay.Logbook.Totals` (within 1 %), and an old or broken file loads as empty without an error.

## Step 2: start screen

- Rows, in order: **Continue** (last place and car), **Free drive** (the place search), **Race tracks**, **Road trip**, **Logbook**, **Settings**, **Quit**.
- Use the pause menu's parts (`OsdsTheme`, row widgets, pad hints). The rows call the screens that already exist.
- The world behind it is the normal start place, already loading, with the car parked and held. Continue must not wait longer than today's start.
- First run, with no saved place: Continue reads **Drive** and starts at today's default place.
- It must not appear in automation, checks, captures, robot drives, or when a start is given on the command line (`-OsdsStart`, `-OsdsWorld`, track and race flags). Every script must run as before.
- A setting turns it off.
- Test: `OSDS.UI.StartScreen.PadOnly`. From the start screen, a drive starts in 3 pad presses or fewer, and every row is reachable by pad alone and by keyboard alone.

## Step 3: road trip

- The player picks a place, or asks for a surprise: a town 15 to 60 km away by road from where the car is.
- Use the route planner and the HUD's turn signs that exist today.
- The finish is within 60 m of the last stop. A card shows time, distance, average speed and "again". The trip goes in the logbook.
- No network or no route: say so in one sentence and stay on the start screen.
- Test: `OSDS.Gameplay.Trip.Finish` on a made-up route with no network.

## Not in this ticket

Challenges, sharing files, photo mode, scores, and any online service.
