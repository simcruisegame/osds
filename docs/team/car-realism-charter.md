# Car realism team: charter

## Goal

Each Drivable car drives and acts like the real car it copies. Proof is a number per car, measured in the game, next to the published number for the real car.

## The cars

| Car file | Real car | Physics file |
|---|---|---|
| `nb2001_lowered` | 2001 Mazda MX-5 Miata (NB2) with a 20 psi turbo build (about 300 hp, estimate) | `data/cars/nb2001_lowered.json` |
| `meridian_z` | 2020 Chevrolet Corvette Stingray Z51 (C8), 8-speed dual clutch | `data/cars/meridian_z.json` |
| `mini15s` | 2015 MINI Cooper S hardtop (F56), 6-speed manual | `data/cars/mini15s.json` |
| `porsche992` | 2020 Porsche 911 Carrera S (992.1), 8-speed PDK | `data/cars/porsche992.json` |

## Metrics per car (game against real)

| Metric | Bench | Gate |
|---|---|---|
| 0-60 mph | `OSDS.Vehicle.CarTrack.<car>` | ±0.15 s (with 1 ft rollout where the magazine uses it) |
| 70-0 mph | `OSDS.Vehicle.CarTrack.<car>` | ±5 ft |
| Skidpad (300 ft) | `OSDS.Vehicle.CarTrack.<car>` | ±0.02 g |
| Top speed | `OSDS.Vehicle.TopSpeed.<car>` | ±6 mph |
| Quarter mile, 0-100 mph | `OSDS.Vehicle.TopSpeed.<car>` (DRAGSTRIP line) | logged against the published run |
| 50-70 mph passing | `OSDS.Vehicle.Passing.<car>` | logged |
| Step steer, lift-off, sine with dwell | `StepSteer`, `LiftOff`, `SineDwell` | the stability gates in the tests |
| Light-pedal pull-away | `OSDS.Vehicle.PullAway` | moves on 30 % and 45 % trigger |

A gap a car cannot close yet is written in its file's `calibration_open`, with the reason.

## Rules

- Every number names its source or says "(estimate)". Free, public sources only (maker spec sheets, magazine road tests, owner forums for gear ratios).
- Published power, torque, gearing and mass are used as published. Only estimates (tyre grip, brake torque, centre of gravity, dampers) are tuned on the benches.
- Before saying a change works: run the benches, then drive it in the game in a visible window and look at the frames.

## Pipeline (one loop)

1. Real data: research the car, record sources in the car file.
2. Measure: `scripts\check.ps1 -Tier full -Filter OSDS.Vehicle` (headless, no GPU), read the bench lines.
3. Compare: the real-vs-game table below.
4. Fix the biggest gap: a data fix first, a physics fix only when data cannot explain it.
5. Re-measure, then a visible drive.
6. Update the table and the car file, open or update the PR.

## Tools

- Benches in `Source/OSDS/Private/Tests/VehicleBench*.cpp` (CarTrack, TopSpeed with drag strip, Passing, ShiftDrive, StepSteer, LiftOff, SineDwell, StaticLoad, PullAway).
- `LAUNCHTRACE` logging in CarTrack for launch problems; `-SimCruiseDriveLog` CSV telemetry while driving.
- Review agents in `.claude/agents/`: automotive-engineer, vehicle-dynamics-physicist, race-engineer, sim-racer.
- No new downloads were needed: all tools are in the repository.

## Real against game

See the table in the PR that adds this page; it is updated every loop.
