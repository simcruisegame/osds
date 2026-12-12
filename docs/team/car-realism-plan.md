# Car realism: plan (December 2026)

Planning page for the car team (charter: [car-realism-charter.md](car-realism-charter.md)). Half the effort goes here, on the gaps, before building.

## 1. What the game is

OSDS is a Windows PC driving game in Unreal Engine 5.8 that builds the US from open data at runtime. The target PC has an NVIDIA GPU (the Owner's 28 W laptop GPU is the floor). All work and all tests run locally on that PC. The player drives on a controller (Xbox pad) or a wheel.

## 2. How the cars drive today

One shared simulation reads one data file per car (`data/cars/<id>.json`, loader `Vehicle/CarDefinitionLoader.cpp`). The forces run on Chaos's physics thread at a fixed 360 Hz (`Vehicle/OsdsVehicleSim.cpp`), converged against 720 Hz.

| Part | What it does now | Code |
|---|---|---|
| Tyres | TMeasy (Rill) handling model: peak and sliding friction per direction, combined slip (Chrono's tmxy blend), load sensitivity, camber thrust, relaxation length, pressure effect per axle | `OsdsTireModel.cpp` |
| Tyre heat | Two-layer thermal model (skin, carcass) plus cavity air; grip depends on skin temperature against a best temperature | `OsdsTyreHeat.cpp` |
| Engine | Torque curve against rpm, friction and pumping losses, engine inertia, idle governor, fuel cut, turbo with spool lag and off-boost fraction | `OsdsPowertrainModel.cpp`, `OsdsVehicleSim.cpp` |
| Gearbox | Manual, dual clutch and torque-converter automatic; a pedal-dependent shift map; auto clutch on manuals; launch control | `OsdsVehicleSim.cpp` |
| Differentials | Open, torque-biasing (Torsen bias, coast bias) and active-lock (C8 eLSD, 911 PTV) | `OsdsDifferential.cpp` |
| Suspension | Per-corner spring (coil rate x lever ratio or wheel rate), anti-roll bars, two-stage dampers or dyno curves, bump stops, roll centres, camber gain, caster, toe | `OsdsSuspensionModel.cpp` |
| Brakes | Torque per axle, rear proportioning knee, ABS at peak slip, parking brake by type | `OsdsVehicleSim.cpp` |
| Aids | Traction control, stability control (yaw-rate against a bicycle model), ABS, as on the real car | `OsdsVehicleSim.cpp` |
| Aero | Drag area, downforce area per axle | `OsdsVehicleSim.cpp` |
| Steering | Rack angle, Ackermann blend, lock-to-lock turns, pad and wheel shaping that never fakes physics | `OsdsVehicle.cpp`, `Gameplay/` |
| Feel | Rumble on the pad, force feedback on a wheel | `Gameplay/OsdsHaptics.cpp`, `OsdsWheelDevice.cpp` |

## 3. Tools we have

- Benches (headless, about 15-20 times real time): CarTrack (0-60, 70-0, skidpad), TopSpeed (now with quarter mile and 0-100), Passing, ShiftDrive, StepSteer (ISO 7401), LiftOff (ISO 9816), BrakeInTurn (ISO 7975), SineDwell (FMVSS 126), HandbrakeTurn, StaticLoad, Convergence, PullAway. Run with `scripts\check.ps1 -Tier full -Filter OSDS.Vehicle`.
- Telemetry: `LAUNCHTRACE` lines in the bench, `-SimCruiseDriveLog` CSV while playing, `-SimCruiseDriveTest` scripted manoeuvres, the in-game telemetry screen.
- Review agents: automotive-engineer, vehicle-dynamics-physicist, race-engineer, sim-racer, drift-tuner.
- Python for curve fitting and plots (on the PC).

## 4. How we compare with the best (research)

| Engine | Tyre model | Other | Source |
|---|---|---|---|
| rFactor 2 (Studio 397) | TGM: physical brush model on a 6-DOF rigid ring, thermal model with specific heat, conductivity and mass, wear | Per-car TGM files built from tyre data | [Studio 397 TGM Tyre Tool quick start](https://www.studio-397.com/wp-content/uploads/2016/12/rF2_TGM_TyreTool_QuickStart_V3.pdf) |
| Assetto Corsa Competizione (Kunos) | "5 point" tyre: several contact points across the tread, flex, camber, heat and wear; 400 Hz physics on console | | [ACC v1.9 physics notes](https://assettocorsa.gg/wp-content/uploads/ACCv19-physics_notes.pdf), [tyre blog](https://www.overtake.gg/threads/assetto-corsa-competizione-the-5-point-tyre-model-blog.171148/) |
| iRacing | "New Tire Model" with thermal layers | Laser-scanned tracks | public dev notes only |
| BeamNG.drive | Node-and-beam soft-body car and tyre; thermal and wear only through mods | The whole chassis flexes | [BeamNG physics](https://beamng.com/game/about/physics) |
| Project Chrono (BSD-3 open source) | TMeasy, Pacejka 89 and 2002, Fiala; Pacejka 2002 without the pressure terms | Multibody suspension | [Chrono tire models](https://api.projectchrono.org/5.0.0/wheeled_tire.html), [TMeasy class](https://api.projectchrono.org/9.0.0/classchrono_1_1vehicle_1_1_t_measy_tire.html) |

Where we stand: our tyre is the same class as Chrono's TMeasy and close to a Magic Formula handling tyre in detail, with a thermal model like the sims'. We run at 360 Hz, near ACC's 400 Hz. What the best sims have that we do not: a tyre with several points across the tread (camber and pressure shift the patch), carcass flex as a rigid ring (low-speed feel, curb strikes), tyre wear, chassis flex, and per-tyre data fitted to real tyre tests. BeamNG has crash deformation, which is out of scope.

## 5. Gaps (what a real owner would notice)

Measured gaps come from the bench run in this PR (table in the PR). Known before it:

1. **Corvette launch**: 0-60 about 3.2 s with rollout against Car and Driver's 2.8 s. The rear tyres give up before the real Michelin Pilot Sport 4S does.
2. **Corvette passing**: 50-70 mph 1.8 s against 2.5 s, from a generic kickdown map.
3. **Miata turbo build launch**: 6.0 s to 60 against an estimated 5.0 s; the bench's pedal feed spins the tyres and the boost drops.
4. **No tyre wear**: grip never fades over a long drive or track day.
5. **No quarter mile or top speed checks** on all cars (added for the drag strip and the Mini in this PR).
6. **Mini 70-0**: about 177 ft against 172 ft (Car and Driver).
7. **No published handling numbers** for the Miata build: the targets are estimates.
8. **Steering feel**: no measured on-centre or steering-torque test against a real car.

## 6. Ideas

Original or borrowed, each one a general method (works for any car file):

- **Launch the way testers do**: a bench driver that holds the rear tyres at their peak slip (the real launch control's job) instead of full pedal. Same driver for every car; it fixes the C8 and Miata launch numbers for the right reason.
- **Drag strip and top speed for every car** from the TopSpeed bench, with published quarter-mile times as targets.
- **Kickdown map from published passing times**: solve each car's kickdown point so 30-50 and 50-70 match the magazine, instead of a fixed 62 %.
- **Tyre wear**: tread depth falls with sliding energy (the heat model already computes it); grip and heat follow. One field per tyre (`tread_life_mj`).
- **Real car card on screen**: the garage shows the real 0-60, braking and skidpad next to the game's own measured numbers, so a player can see the car is honest.
- **Owner-car fit**: when the Owner can drive his own Miata on a known road with a phone logging GPS and acceleration, the same road in the game gives a direct real-vs-game check.

Baseline car features a game like this should have: tyre pressure and camber setup (have), brake bias (have, fixed per car), gear ratios in the tune screen, tyre wear, a telemetry screen (have), a dyno run (power curve on screen), and a launch control button for cars that have it.

## 7. Ranked plan (each with its test)

| # | Item | Test that proves it |
|---|---|---|
| 1 | Measure every Drivable car on every bench; real-vs-game table | Table in the PR, all bench lines logged |
| 2 | Peak-slip launch driver for the 0-60 bench | C8 0-60 within 0.15 s of 2.8 s with rollout; 911 still within band; Miata near its 5.0 s estimate |
| 3 | Kickdown point per car from published passing times | C8 50-70 within 0.2 s of 2.5 s |
| 4 | Mini braking into band | Mini 70-0 within 5 ft of 172 ft |
| 5 | Drag strip targets on all four cars | Quarter mile within 0.3 s of the published run (after the rollout) |
| 6 | Tyre wear | A 30 min track bench loses a measured share of grip; street driving barely any |
| 7 | Gear ratios and final drive in the tune screen | Changing the final drive changes the TopSpeed bench as the ratio says |
| 8 | Dyno screen | The plotted curve equals the car file's torque curve x boost |

Visible drives in the game after each item that changes how a car drives.
