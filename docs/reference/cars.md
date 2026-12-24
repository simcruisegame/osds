# Cars

All the details. The short page with pictures: [cars.md](../cars.md).

## In short

- This page is about the cars: which cars you can drive, where their numbers come from, and how they are checked. It is for curious players and for anyone adding or tuning a car.
- **Four drivable road cars** are in the car picker: Green Bean, a turbocharged 2001 roadster (the default), Biggie, Danke and our own Carbon Coupe (new in 4.4). Six race cars follow them. The Mid-Engine V8 was in 3.0; it waits for a clean model (see Removed), and its car file, sources and benches stay. The other car files stay as traffic cars.
- Removed in December 2026, because their models came from other games (issue 211): the large pickup, the large SUV and the body of the Mid-Engine V8. `data/assets/licences.json` lists the three models (`refused_models`), and the licence check fails if one comes back.
- Each car is one data file in [`data/cars/`](../../data/cars/). Adding a car means writing data, not code.
- Numbers come from published sources (maker specs, magazine road tests), and each one names its source. Guesses are labelled as estimates.
- Every road car is tested against a road test: 0-60 mph, 70-0 mph braking and skidpad grip. It must land within 0.15 s, 5 ft and 0.02 g. Where no road test gives a number, the target is an estimate and carries a \*.
- **Eight cars have no road test:** the six race cars, the lowered 2001 roadster and the Compact SUV. All their targets are our estimates, so meeting them shows that the car drives as we meant, not that it matches a real one. The bench prints `ESTIMATE` for them, never `PASS`.
- **Some road cars have one or two estimated targets:** the Sixties Convertible (skidpad; its braking is worked out from another test), the stock 2001 roadster (braking and skidpad are the 1999 car's), the Electric Sedan and the Eighties V8 Coupe (braking). The All-Wheel Coupe and the Carbon Coupe have not been on the bench yet, so their files have targets but no results.
- **Stability control (ESC)** is on the cars that have it in real life (Mid-Engine V8, Electric Sedan, Family Minivan, Compact SUV, Biggie). The roadsters, the Sixties Convertible and the Eighties V8 Coupe never had it.
- **Tyre pressure** is set per axle from the door sticker and can be tuned (18-40 psi); grip follows the pressure the way measured tyres do. **Parking brakes** are lever, foot or electric as on the real car; only lever and foot brakes lock the rear wheels for a handbrake turn. See [Car file fields](#car-file-fields).
- In manual mode the game works the clutch for you by default: tap RB / LB (E / Q) to shift. You can switch to your own clutch. See [controls.md](controls.md#gearbox).
- The car bodies come from real 3D models on Sketchfab (CC BY 4.0), and Biggie from the CARLA simulator (CC BY 4.0). The Carbon Coupe is our own model (MIT). Tyres show no brand lettering.

**On this page:** [The garage](#the-garage) · [How a car is calibrated](#how-a-car-is-calibrated) · [Models](#models) · [Adding a car](#adding-a-car) · [Car file fields](#car-file-fields)

## How the car files are read

- Powertrain, suspension, tyres, brakes and aerodynamics all read their numbers from the car file.
- The physics is shared by all cars. In the Unreal client the file is read by `Vehicle/CarDefinitionLoader` and the forces are computed in `Vehicle/OsdsVehicleSim` (see [unreal-architecture.md](../unreal-architecture.md#vehicle-physics-core)).
- The Godot client, which the Unreal physics was ported from, read the file through `godot-final:game/CarSpec.gd`, with the physics in `godot-final:game/Powertrain.gd` (contacts, tyres, engine or motor, gearbox, differentials) and `godot-final:game/CarSuspension.gd` (springs, anti-roll bars, dampers, limited-slip split). Several sections below still name these Godot checks; their Unreal versions are the `OSDS.Vehicle.*` tests.

## The garage

The ten selectable cars include the four road cars above and six race cars — Stock Car, Stock Car 2026 (the current US rules), Open-Wheel Car, Endurance Prototype, GT1 and Formula Car. The default uses `nb2001_lowered.json`. The tables also include vehicles used for calibration and traffic.

`OSDS.Vehicle.DrivableBrakeInTurn` runs each selectable car in a steady 0.5 g corner and applies 30% and 60% brake in separate runs. It records deceleration, peak sideslip and spins. A car with `race_brake_front_share` (the front's share of `brake_front_nm` + `brake_rear_nm`, 4.4) must also stay under 5 degrees of sideslip. These measurements describe the simulation. Real-world calibration requires independent measurements.

| File | Name | Layout | Reference car | 0–60 mph | 70–0 mph | Skidpad |
|---|---|---|---|---|---|---|
| `nb2001.json` | 2001 Roadster (stock reference) | front engine, rear drive, 5-speed manual | 2001-05 roadster, US | 7.75 s (7.8) | 172.9 ft (173§) | 0.875 g (0.89§) |
| `nb1999.json` | 1999 Roadster Sport (calibration reference) | front engine, rear drive, 5-speed manual | 1999 roadster, sport trim | 7.99 s (7.97) | 172.9 ft (173) | 0.884 g (0.89) |
| `meridian_z.json` | Mid-Engine V8 | mid-engine V8, rear drive, 8-speed dual clutch | 2020 mid-engine V8 sports car | 3.55 s (2.8†) | 152.0 ft (148) | 1.025 g (1.03) |
| `mustang65.json` | Sixties Convertible | front engine, rear drive, V8 four-barrel, 4-speed manual | 1965 V8 convertible | 9.00 s (8.9) | 259.3 ft (264‡) | 0.699 g (0.70*) |
| `porsche992.json` | Danke | rear engine flat six twin turbo, rear drive, 8-speed dual clutch | 2020 rear-engine sports coupe, US | 3.12 s with rollout (3.0) | 133.4 ft (136) | 1.076 g (1.06) |
| `stockcar.json` | Stock Car (generic, no series named) | front V8, rear drive, 4-speed manual, no ABS | Gen 4-era stock car figures (estimates where no source) | 3.33 s (3.4\*) | 144.5 ft (145\*) | 1.37 g (1.37\*) |
| `ovalcar.json` | Open-Wheel Car (generic) | mid 2.2 twin-turbo V6, rear drive, 6-speed paddle shift | published oval open-wheel class figures | 2.55 s (2.6\*) | 97.3 ft (97\*) | 1.63 g (1.63\*) |
| `prototype.json` | Endurance Prototype (generic) | mid 4.2 V8, rear drive, 6-speed paddle shift | published second prototype class figures (2017 on) | 2.54 s (2.6\*) | 104.3 ft (104\*) | 1.53 g (1.53\*) |
| `gt1.json` | GT1 Race Car (generic) | 7.0 V8, rear drive, 6-speed sequential | published GT1 class figures (2005-2009) | 2.72 s (2.75\*) | 112.0 ft (112\*) | 1.42 g (1.41\*) |
| `formulacar.json` | Formula Car (generic) | mid 1.6 turbo V6, rear drive, 8-speed paddle shift | the 2022 rules as published | 3.27 s (3.25\*; real cars about 2.6 s) | 97.6 ft (97\*) | 1.56 g (1.57\*) |

The 0-60, 70-0 and skidpad targets of all six race cars are estimates (`"targets_measured": false` in their files, as in the lowered 2001 roadster's and the Compact SUV's).

**New in 4.4: the Carbon Coupe** (`carboncoupe.json`, our own generic small mid-engine coupe with a carbon tub: 1.75 turbo four behind the seats, rear drive, 6-speed dual clutch, no power steering). The body and cabin are our own model, with no maker and no badge. The driving figures are the published ones of one car of this class ([research and sources](../../lab/cars/carboncoupe-research.md)). Targets, from one Car and Driver test on the optional tyres, read in a repost: 4.3 s with rollout, 148 ft, 0.97 g. It has not been on the bench yet, so there are no results. The model is one file, `data/art/cars/carboncoupe/carboncoupe.glb` (8.1 MB, 247,026 triangles, own drawn textures). The screen behind the wheel shows live engine speed and road speed, always in mph. The turn signals and the reversing lamps are modelled but do not light: no car in the game has them yet. There are no lower detail levels.

The sixth race car, Stock Car 2026 (`nextgenstock.json`, generic, the current US stock car rules, new in 4.2), has no row yet: its 0-60, 70-0 and skidpad targets are estimates, kept with their sources in the car file.

### The traffic cars you can drive

Every model that parks and drives in traffic is also a car you can drive (pick it with **Car** in the road atlas, or `-OsdsCar=<id>`). Each has its own driving file with its real counterpart's data, and the Unreal bench (`OSDS.Vehicle.CarTrack.<id>`, 12 November 2026) drives it against the real car's instrumented test:

| File | Name | Layout | 0–60 mph | 70–0 mph | Skidpad | Target source |
|---|---|---|---|---|---|---|
| `model3.json` | Electric Sedan | rear motor, single speed | 5.34 s (5.4) | 165.6 ft (165\*) | 0.896 g (0.88) | Car and Driver |
| `odyssey18.json` | Family Minivan | 3.5 V6, 9-speed automatic, FWD | 8.24 s (6.7†) | 183.5 ft (180) | 0.750 g (0.74) | Car and Driver |
| `crv25.json` | Compact SUV | 1.5 turbo, CVT, FWD | 8.25 s (8.3\*) | 175.8 ft (175\*) | 0.814 g (0.82\*) | estimates |
| `mini15s.json` | Biggie | 2.0 turbo four, 6-speed manual, FWD | 6.62 s with rollout (6.6) | 176.3 ft (172) | 0.904 g (0.91) | Car and Driver |
| `camaro87.json` | Eighties V8 Coupe | 5.7 V8, 4-speed automatic, RWD, no ABS | 7.46 s† (6.8) | 207.1 ft (208\*) | 0.856 g (0.85) | Road & Track |

\* estimated or derived target (named in the file's `sources`). † open item, stated in the file: the Eighties V8 Coupe takes 7.46 s, the same in 4.3 and 4.4. By calculation (`lab/cars/straight_line.py --splits`) it loses the time below 30 mph, where the rear tyres' grip holds it back; from 30 to 60 mph it is a little quicker than the real car, but only because it runs at curb weight (3,490 lb) and the magazine's car weighed 3,720 lb. It is not known whether Road & Track's 1986 clock started at rest, as ours does, or after the first foot, which is worth 0.40 s here; the test is in the full tier only, so a fast run does not show the miss. `OSDS.Vehicle.LiveAxle.camaro87` fails outside 6.5-7.3 s, open item or not. The Family Minivan's front tyres hold it to about 0.38 g off the line under traction control, and the converter has no lock-up clutch, so it slips about 13 % in second and third where the real nine-speed is locked. The Electric Sedan's data is the retired Volta's (it was this car under another name). The older sedan and the full-size SUV still cannot drive or park: the sedan's wheels are merged into its body and the full-size SUV's materials are unnamed.

The Compact SUV and Family Minivan models have no cabin inside, so the game shows them from the chase view when you choose the driver's seat (and the engine and road sound take the outside pickup). The Family Minivan model is the Japanese-market 2020 facelift body on the US 2018 car's data.

**Torque converter.** An `automatic` now multiplies the torque it passes while its turbine runs slower than the engine, as a real converter does: `converter_stall_ratio` at a standstill (1.8–2.0 here) falling linearly to 1 at `converter_coupling_ratio` (0.87). Cars without the field (every earlier car: they are manual or dual-clutch) are unchanged. The automatics also set `upshift_min_omega` to 95 % of `upshift_rpm`: with a slipping converter an upshift could come early enough for the kickdown to take it back (a 1-2-1-2 hunt that cost the Family Minivan 0.6 s).

### The method: a real car's data, then the bench

Every car follows the same steps, so a new car is measured, not guessed. `scripts/osds-cars/make_traffic_cars.py` writes the five files above this way and is the template for the next one.

1. **Published data first**, each with its source in `sources`: mass as tested, weight split, wheelbase and track, tyre sizes, engine power and torque peaks, gear and final-drive ratios, drive layout.
2. **Targets from one instrumented test**: 0–60 mph (from rest; the bench has no 1 ft rollout), 70–0 mph and skidpad g, from Car and Driver, Motor Trend or Edmunds. A target scaled or estimated (60–0 to 70–0, a sister model) says so.
3. **Estimates labelled**: centre of gravity, inertia (from the body box), spring rates from ride frequencies of the class, dampers, brake torque, converter.
4. **Calibrate only the estimates on the bench**: braking distance sets `static_mu`, the skidpad sets `lateral_grip_scale`, the launch sets launch speed and converter inside real limits. Published torque is never scaled.
5. **Stability gate**: `OSDS.Vehicle.LiftOff.<id>` must not spin at 0.3 or 0.5 g lift-off or trail braking; `StaticLoad.<id>` must carry the weight at the file's split and ride height.
6. **What is left open is written down** in `calibration_open`, with the reason, so the test reports it instead of failing.
7. **Look at it**: the turntable (`-OsdsTurntable=<id>`) photographs the fitted model, the cockpit and the steered cockpit, to compare with photographs of the real car.

§ The NB2 row is the Unreal bench (`OSDS.Vehicle.CarTrack.nb2001`). The downloaded model (niev, CC BY 4.0) is the 2001-05 NB2 facelift, so the player car is labelled as one (owner decision, 11 November 2026): the BP-Z3 engine with sequential valve timing (142 hp at 7000 rpm, 125 lb-ft at 5500 rpm, the maker's US specification), 2,387 lb curb weight; chassis, tyres, brakes and gearing carried over from the 1999 Sport. Its 0-60 target is the one published NB2 figure found (7.8 s, Consumer Guide); no published NB2 70-0 or skidpad was found, so the 1999 numbers stand in as stated open items. The NB2 body is stiffer than the NB1, which the simulation cannot show yet (no chassis compliance). Tyres carry no brand lettering (owner decision): the tyre material replaces every model's tyre texture with plain rubber.

Other results are from `checks/CarTrack.gd` (Godot, tag `godot-final`); published targets in brackets (mostly Car and Driver instrumented tests, cited in each file's `sources`). \* estimated target. ‡ derived from Car Life's measured 20 ft/s² from 80 mph (drum brakes). † open item, stated in the file: the magazine omits a 1 ft rollout worth about 0.3 s on a launch this hard while the bench times from rest, and from pedal-down at idle, where the car's launch control holds the engine at launch speed before the brake is released (not modelled). Before the slip-ratio tyre curve (main on 10 November 2026) the same bench read 7.95, 3.60 and 9.00 s; the roadster's 0.04 s comes from the driveline fix below, not from its tyres.

The 1999 roadster is the original car of the game and keeps its own detailed model (`CarFinish.gd`); the Sixties Convertible wears a real model downloaded from Sketchfab (see below). Four cars whose bodies were generated in Blender, the Kestrel S, Tora RS, Volta and Bison XL, were removed in November 2026 because their generated models did not look like real cars; their calibrated car files remain in the git history for when real models are found. A saved choice of one of them, or `--car=` with an id that no longer exists, opens the 1999 roadster (`checks/CarRoster.gd` checks this).

## How a car is calibrated

`checks/CarTrack.gd` runs every car through three tests on a flat pad:

- **0–60 mph**: full throttle in automatic from rest (the same procedure as `checks/Track.gd`), timed from rest without the magazines' 1 ft rollout. Every car gets the same full pedal, with or without traction control: there is no bench driver feeding in the throttle, so the time is what a player on the keyboard (whose accelerator is all or nothing) gets. The speed at which the automatic clutch bites (`launch_rpm` + `launch_rpm_per_throttle` × pedal) is part of each car's file and explained in its `sources.launch` where it was chosen for this curve (Mid-Engine V8 3000 rpm: its launch is tyre-limited, so a higher speed only revs the engine longer before the clutch bites).
- **70–0 mph**: full service brake, distance in feet. Cars with ABS (`abs_enabled`) hold each tyre at its peak slip, in either direction of travel; cars without lock their wheels and slide.
- **Skidpad**: a ramp steer at the speed a 300 ft circle needs for the target grip: steady speed, steering rising 0.6 % a second, and the peak one-second mean of lateral acceleration before the body slip angle passes 10°. It needs no path-following driver, so it does not depend on controller tuning; on the 1999 car it reads 0.884 g where `Track.gd`'s tuned circle driver demonstrates 0.885 g.

Bands: 0–60 ±0.15 s, 70–0 ±5 ft, skidpad ±0.02 g. A car outside them fails `sh scripts/check.sh` unless its file states the gap in `calibration_open`. A car whose targets are all estimates sets `"targets_measured": false`; the bench still checks the bands but prints `ESTIMATE` instead of `PASS`.

### Lift-off and trail braking (stability in a turn)

`checks/LiftOff.gd` (default suite) is every car's stability gate, after ISO 9816 (power-off reaction in a turn) and ISO 7975 (braking in a turn). A path and speed driver holds the car on a 40 m circle at 0.3, 0.5 and 0.7 g; then the wheel is frozen and the driver either closes the throttle over 0.1 s, or closes it and from 0.2 s squeezes the brake over 0.3 s to a pedal worth 0.15 g. It reports the yaw-rate ratio at 1 s (ISO 9816's measure: above 1 the car tucks in), the yaw overshoot, body sideslip at 1 s and its peak, the settling time and the deceleration. Gate: no car spins (sideslip past 8°) at 0.3 or 0.5 g, and no automatic ever selects reverse while rolling forward; 0.7 g is reported. `--radius=100` repeats it on ISO's larger circle, `--trace` prints each tyre's load, slip angle and slip ratio, and `--set=field=value` overrides a car-file field for experiments.

On the 1999 roadster a lift at 0.3–0.5 g gives a yaw-rate ratio of 1.01–1.07 with at most 1.2° of sideslip, settling at once; the trail brake 0.99–1.13 and 1.3° (40 m circle). That is the mild tuck-in owners describe ("with power off through a corner the miata tended to understeer slightly", [Grassroots Motorsports forum](https://grassrootsmotorsports.com/forum/grm/practice/12785/page3/); reviewers call the handling "balanced and forgiving", [Cars.com](https://cars.com/research/mazda-mx_5_miata-1999)); no instrumented lift-off test of the roadster has been found, so the comparison is qualitative. At 0.7 g it tucks in more (ratio 1.19 lift, 1.43 brake, 4.8° peak) and still recovers.

The roadster's road spins in the November 2026 field test were not its chassis: the automatic selected reverse whenever the brake input was between 0 and the 0.01 brake threshold while rolling forward, and stayed in reverse while the brake was held, so the clutch drove the rear wheels backwards mid-corner. Every car did it (108–1,186 ticks per Tail of the Dragon run); the light rear-drive roadster, whose small brake pedal for a given deceleration spends longest in that band, spun. `Powertrain.gd` now changes direction only below 0.45 m/s, like a real selector's reverse inhibitor. Rear brake bias (50:50 or 75:25), an open differential, zero toe, no rear camber gain, load sensitivity 0–0.2, a 15 % larger yaw inertia and a 4.5 cm higher centre of gravity each moved the 0.7 g results by at most 0.11 in yaw-rate ratio and 0.6° in sideslip, so no chassis value was changed.

The roadster's suspension travel is consistent with what owners measure: the car sits about 2 in (51 mm) above its bump stops (14 in to 12 in fender height, [Classic Motorsports forum](https://classicmotorsports.com/forum/grm/miata-bump-stop-question/172527/page1)); the file has 54 mm to the bump rubber and the hard stop 143 mm above ride height. The bump-stop ticks the field test counted on smooth roads came from `RoadDrive.gd` dropping the car from 0.35 m at the start and from the reverse-gear wheel hop; the drive now sets the car down at its ride height and prints where any bump stop is reached.

### Full inputs at speed

`OSDS.Vehicle.InputSweep.<car>` gives every car the largest input a key, a stick and a wheel can make at 60, 100 and 150 mph (the formula car also at 190): held, then with a lift, a full brake, full power, or a flick the other way. It runs on cold and warm tyres and, for cars with ride-height aero, with the aero balance fixed. It prints body slip, yaw rate, tread temperature, grip used and the first axle to lock. It reports and does not fail a car; the mark it counts against is body slip under 10 degrees and back in line within 2 s (both estimates).

A calculation with the same equations in a Python script (not a game run) found, in 4.3: opposite lock on keys and stick kept its whole 5 degrees past the slide at any speed, and threw cars the other way at 100 mph and over (fixed: it now shrinks with speed, `osds.Steer.CatchTaper`). Still open until the game run: full brake without ABS, full power without traction control in the race cars, and the formula car spinning when a wheel is turned a quarter turn at 150 mph or more, which stops when its aero balance is fixed. Cold tyres explained few of the slides.

### The Unreal client's benches

The Unreal client (see [unreal-architecture.md](../unreal-architecture.md#vehicle-physics-core)) runs the same procedures as automation tests on a runtime-spawned flat pad, with the physics on Chaos at a fixed 360 Hz (`OSDS.Vehicle.CarTrack.<car>`, `LiftOff.<car>`, `StaticLoad.<car>`, `Convergence.<car>`; [unreal-building.md](../unreal-building.md#automation-tests)). Results on 11 November 2026, against Godot 4.7.2 running `checks/CarTrack.gd` and `checks/LiftOff.gd` on the same day:

| Car | Unreal 360 Hz | Unreal, Godot's 60 Hz scheme | Godot | Target |
|---|---|---|---|---|
| 1999 roadster | 7.97 s · 171.9 ft · 0.884 g | 7.99 s · 172.9 ft · 0.884 g | 7.99 s · 172.9 ft · 0.884 g | 7.97 s · 173 ft · 0.89 g |
| Sixties Convertible | 8.95 s · 263.6 ft · 0.698 g | 9.01 s · 259.3 ft · 0.699 g (car file as is) | 9.00 s · 259.3 ft · 0.699 g | 8.9 s · 264‡ ft · 0.70\* g |
| Mid-Engine V8 | 3.46 s† · 150.1 ft · 1.024 g | 3.47 s · 151.7 ft · 1.025 g | 3.55 s† · 152.0 ft · 1.025 g | 2.8 s · 148 ft · 1.03 g |

With Godot's own stepping (60 Hz contacts, six wheel substeps) the Unreal port reproduces Godot to the printed digit for the roadster and for the Sixties Convertible's stop and skidpad, and within 0.01 s for the Sixties Convertible's launch. The Mid-Engine V8's Godot launch is 0.08 s slower because Godot's 60 Hz contact step lets its left and right tyre loads swap every tick under traction control, a numerical roll oscillation that costs grip; the Unreal model does not show it and from 120 Hz up every rate gives 3.46–3.47 s. The 360 Hz results are converged: 720 Hz moves none of them by a fifth of its band.

What slows a car with the foot off (4.4, `OSDS.Vehicle.RoadLoad.*`; the numbers for every car: `python lab/cars/road_load.py`):

- **Engine braking.** The wheels turn the engine through the driveline, so its losses add to the engine's drag (÷ `driveline_efficiency`). Up to 4.3 they were taken off it (×), 20 % too little on the roadster. `osds.Vehicle.EngineBrakeLosses 0` goes back.
- **Rolling.** With `osds.Vehicle.RollingByLoad 1` each tyre rolls against the load on it: downforce and banking add, a wheel in the air has none. It is 0 in 4.4 (the car's weight only, as in 4.3): with it on, two robot laps at Austin, Texas failed (`OSDS.Vehicle.RobotLap`).
- **Losses once.** That certified figure holds part of the driveline's losses already, so on those cars the gears take only half of theirs (estimate). Before, they counted twice, and Danke and Biggie were too slow.
- **Certified road load.** `road_load_crr` and `road_load_n_per_mps` replace `rolling_resistance` on cars whose maker's coast-down figures are in the EPA test car lists (Danke, Biggie, Carbon Coupe): a rolling coefficient, and a part that grows with speed. `osds.Vehicle.RoadLoad 0` goes back.

The automatic follows a shift map that depends on the pedal, as a real transmission controller's does (`OSDS.Vehicle.Model.ShiftMap`). A light pedal changes up early and lets the engine lug before changing down; the floor runs to `upshift_rpm` and kicks down a gear whenever the lower gear fits under it; the downshift always lands below 92 % of the upshift point; below 95 % pedal it also waits until the pedal is held (0.4 s time constant), lands below 92 % of the upshift point of a pedal 0.2 lighter, and drops one gear a second at most, so a moving foot does not make it hunt (estimates; `osds.Vehicle.SteadyShifts 0` turns that off, `OSDS.Vehicle.Model.ShiftSteady` and `ShiftRamp` check every car); it never changes up on the brakes; and above 0.3 g of cornering it holds the gear unless the engine would hit the fuel cut or lug. The roadster changes 1–2 at 2550, 3770 and 6700 rpm at 15, 45 and 100 % pedal (it held first to 6700 rpm at any pedal before). Optional fields: `upshift_rpm_light` (default the larger of 2.5 × idle and 36 % of `upshift_rpm`), `downshift_rpm_light` (the larger of 1.5 × idle and 19 % of `upshift_rpm`), `kickdown_rpm` (62 % of `upshift_rpm`); `downshift_rpm` is the half-pedal downshift. With the map and the corner hold the benches read: roadster 7.97 s · 171.9 ft · 0.880 g, Sixties Convertible 8.95 s · 265.7 ft · 0.698 g, Mid-Engine V8 3.46 s · 148.6 ft · 1.024 g (the full-throttle launch is unchanged; the stops and skidpads move by the gear the car is in).

LiftOff matches Godot case for case: the roadster's lift and trail-brake yaw-rate ratios are 1.01–1.07 and 0.99–1.13 at 0.3–0.5 g with at most 1.2° of sideslip, and 1.19 and 1.43 at 0.7 g with a 4.8° peak (Godot 1.19, 1.42, 4.8°); the Sixties Convertible finds no steady state at 0.7 g in both (its skidpad is 0.70 g); no car spins at a gated level and no automatic selects reverse while rolling. Static loads carry each car's weight with the file's front share to four digits, level, at the 217 mm static suspension length.

One estimated value is calibrated differently in Unreal, through an overlay that leaves the canonical file alone: `Content/Vehicle/Calibration/mustang65.json` scales the Sixties Convertible's estimated drum torques by 0.975 (809 and 488 N·m, bias unchanged). Its 70–0 is brake-torque limited (no wheel locks above 11 m/s), and at the converged rate the original torques stop it in 257.8 ft, 1.2 ft outside the band (Godot's coarser step read 259.3 ft, 0.3 ft inside); 0.975 puts it at Car Life's measured 0.62 g. The bench logs every overlay field it applies.

What is published is used as published: mass, weight split where the maker gives it, engine power and torque, gear ratios, tyre sizes, wheelbase and track. What is not published is estimated and labelled in `sources.estimates`: centre-of-gravity height, inertia (scaled from the 1999 car by mass and size), spring and anti-roll rates (from ride frequencies typical of the class), dampers, brake torque and the tyre model's grip. The tyre grip is the main calibration handle: braking distance sets the longitudinal grip (`static_mu`), the skidpad sets the lateral factor (`lateral_grip_scale`), and launch settings are only tuned inside realistic limits. Published torque is never scaled to make a number.

## Models

Each car file names its model in `model_scene` and the driver's eye point in `driver_eye`; `godot-final:game/CarBody.gd` mounts the model, spins and steers the wheels, turns the steering wheel, lights the brake lamps and puts the camera in the driver's seat. The 1999 roadster keeps its detailed `CarFinish.gd` model and cockpit; the Sixties Convertible uses a downloaded model (below). Pick a car with **Car** in the road atlas (Tab); the drive reopens at the same place. `--car=<id>` selects one on the command line.

### The 1999 roadster against photographs

`checks/CarTurntable.gd` (`--car-turntable DIR --quality=ultra [--lamps]`, windowed) photographs the car as the game builds it, alone on a neutral pad, from eight angles, the top, close-ups of a headlamp, tail lamp, wheel and the cabin, and the driver view; [lab/miata/appearance/turntable](../../lab/miata/appearance/turntable/README.md) sets these beside Commons photographs of 1999 cars, including a green 1999 with the body-colour factory hardtop like the game's. From that comparison `CarFinish.gd` now smooths the faceted hardtop and glass, uses a lighter green-tinted glass, black trim, underbody and wheel liners, a slimmer body-colour windscreen frame, the black cowl grille, larger mirrors at the front corner of the doors, darker metallic wheels, a green (not chrome) hood from the seat and a hardtop lining in the driver view. **L** switches the head lamps: the lenses glow, two low-beam spot lights light the road, the amber markers glow and the stop lamps keep a dim tail glow. The headlamp opening, the rear bumper, the hardtop's rear glass and the coarse body shell still differ and need a new model; the physics, mounts and collision are unchanged. The [taste test of 10 November 2026](../../lab/taste/2026-11-10/README.md) ranks what is left. First come the rippled panel reflections, then a windscreen about 15° too upright with a hardtop that sits too high, then a swept-spoke wheel where the 1999 15-inch alloy has straight, flat spokes. After those come the slit headlamp, the stand-in cabin seen through the glass, the black-silhouette paint at dusk and the egg-shaped mirrors on stalks.

The Blender tooling that generated the retired cars' bodies (`authoring/cars/build_car.py` and its modules; see [authoring/cars/README.md](../../authoring/cars/README.md)) is kept for future cars, but only a model that looks like the real car ships. Better models are a welcome contribution: CC0 or CC BY, with four separable wheels or the node names that README lists.

## Real models from Sketchfab

The Sixties Convertible uses a downloaded model. The Mid-Engine V8 (formerly shipped as Meridian Z) has no model now. The older rear-engine sports coupe body is by Nieve5677 (CC BY 4.0; its title is in the credits); its four wheels are one node, so the rig cuts them by geometry, and the crest and lettering are removed. A car file with `"model_rig": {"fit": true}` is fitted by `godot-final:game/ModelRig.gd` when the car loads. It finds the four wheels, by name when the author separated them or by cutting every triangle within a tyre radius of each ground-contact patch out of the body (the Sixties Convertible, whose wheels were merged into the body). It scales the model to the spec's wheelbase, turns it to face −Z, sets the hubs at static ride height, maps brake-lamp and glass materials, and hides badge surfaces. `checks/RigProbe.gd` prints what it found. Fitted sizes match the real cars: Sixties Convertible 4.62 m long (4.61 m real).

## Add your own car

You can drive a 3D model you made, for example with [Meshy](https://www.meshy.ai). No files to edit.

1. Make a car and download it as **GLB**. Ask for a whole car on four wheels, with no stand or floor under it.
2. Stop the car in the game. Open the menu, **Your car**, **Add your car**.
3. Pick your model. New files in Downloads are listed; **Choose a file** finds any other.
4. Pick which car it should drive like.

The game finds the four wheels, cuts them out so they turn and steer, scales the car to the one you picked and puts you behind it. If it drives backwards, open **Add your car**, your car, **Turn it round**. **Remove it** deletes only the game's copy.

The wheels decide which way is up, so vans, buses, box trucks, forklifts and lifted 4x4s stand upright even when they are taller than wide, and a file that lies on its side is stood up. If the guess is wrong, **Stand it up** tries the next side that has four wheels under it. A truck with three axles in one welded piece is not read yet. Motorbikes and bicycles are refused.

- The model has no cabin, so the driver view shows the car from behind.
- Up to 256 MB and 2,000,000 triangles. 100,000 triangles is plenty.
- Your file stays on your PC. Only use a model you are allowed to use, and check the maker's licence before you share pictures or the model: some free plans ask for a credit.
- Cars are kept in `Saved/PlayerCars/<id>` (`car.json`, `presentation.json`, `model.glb`), so you can still change the numbers by hand.

## Traffic models from Sketchfab

Moving and parked traffic use only real models listed in `data/art/traffic/manifest.json`: Sixties Convertible, a 2018 sedan, 2025 Compact SUV, a full-size SUV, Family Minivan and Electric Sedan (all CC BY 4.0, credited in `licenses/Traffic models.txt`). The old low-poly sedan and pickup are no longer used for traffic, and the generated garage bodies have been removed from the game. Each merged model gets detail levels rebuilt at load, and `checks/TrafficLineup.gd` renders the fitted fleet in a row to check orientation (a model showing its tail from the front needs `"flip": true`). A model is accepted only if it looks at least as good as these; the Silverado (wheels missing) and Transit Connect (transparent materials) were rejected. `authoring/cars/sketchfab.mjs` fills that manifest:

```
bun authoring/cars/sketchfab.mjs search "generic sedan"
SKETCHFAB_API_TOKEN=… bun authoring/cars/sketchfab.mjs fetch <uid> --kind=sedan --length=4.7
```

Only CC0 and CC BY models are accepted. Models with a car maker in the title are refused unless you pass `--allow-brand` (then remove the badges). The token is your own, from sketchfab.com → Settings → Password & API; it is never written anywhere. Models are normalised at load (long axis along the road, scaled to `length_m`, wheels on the ground); set `"flip": true` in the manifest if one drives backwards. Credits go to `licenses/Traffic models.txt`.

## Adding a car

1. Copy the closest file in `data/cars/` and change `id` (the file name), `name`, `make` and `body`.
2. Fill in what is published, with a source for each in `sources`. Prefer manufacturer specification sheets and instrumented magazine tests.
3. Set the targets (`target_0_60_s`, `target_70_0_ft`, `target_skidpad_g`) from one instrumented test.
4. Run `powershell -ExecutionPolicy Bypass -File scripts\check.ps1 -Filter OSDS.Vehicle.CarTrack.<id>` and adjust only the estimated fields until the car is inside its bands (see [unreal-building.md](../unreal-building.md)).
5. Run `scripts\check.ps1`; the other cars must not move.

Name a car by its model, as the other files do ("2001 Roadster", "Mid-Engine V8"), and keep manufacturer logos and badges off the models.

## Car file fields

`godot-final:game/CarSpec.gd` lists every field with its unit and the 1999 car's value as the default; the main groups are mass and body, geometry, tyres, steering, brakes, aerodynamics, engine (`combustion` with a torque curve, or `electric` with peak torque, power and speed), gearbox and clutch, drivetrain (`rwd`, `fwd` or `awd` with a centre split and differential bias ratios; every car here is `rwd` and combustion, and the other layouts and the electric motor stay supported for future cars), suspension per axle, and the calibration targets. `axle_grip` gives staggered tyres their own grip per axle.

The tyre's longitudinal grip follows a slip-ratio curve: full grip (`static_mu`) up to `slip_ratio_peak` (0.10), falling by `slip_ratio_falloff` toward a locked or spinning wheel (reached at 3.5 × the peak). The Mid-Engine V8, on radials and with ABS, sets 10 % (dry asphalt slides at 83–94 % of the peak: Wong, *Theory of Ground Vehicles*, table 1.3). The default is flat (0), and the 1999 roadster and the Sixties Convertible keep it: the roadster's only braking figure is a locked-wheel stop without ABS, which fixes the grip of a sliding tyre, and a fall-off would need an unmeasured peak above it (peak 1.07 sliding to 0.963 raised its trail-braking grip 5.3 %); for the Sixties Convertible an estimated bias-ply curve (peak 0.15, 25 % fall-off) made the full-throttle 0–60 10.7 s and 10 % made it 9.35 s against Car Life's 8.9 s.

`"tyre_model": "tmeasy"` (the 2001 roadster) replaces that curve and the friction ellipse with G. Rill's TMeasy tyre, as Project Chrono implements it (`ChTMeasyTire`, BSD-3): one force-over-slip curve per direction from its initial stiffness, its peak and the slip of the peak, and its sliding force and the slip where full sliding starts, each given at the nominal load (`reference_corner_load_n`) and at twice it (forces interpolated quadratically, slips linearly), combined along the slip direction, so a wheel spinning or locking loses side grip in proportion. The default shape is Chrono's `GuessPassCar70Par` set: side-force stiffness 16.0 and drive stiffness 18.4 per unit slip times the load, peak at slip 0.149 (about 8.5 degrees) and 0.139. A car sets four grip levels: `tmeasy_peak_mu_x` and `tmeasy_slide_mu_x` (braking and drive), `tmeasy_peak_mu_y` and `tmeasy_slide_mu_y` (side), fitted to its published 70-0 stop and skidpad by `scripts/fit-tyres.ps1 -Cars <id>` (it runs the CarTrack bench and scales the four levels until both match within 1.5 %); `tmeasy_stiffness_x`/`_y`, `tmeasy_peak_slip_x`/`_y` and `tmeasy_slide_slip_x`/`_y` override the shape where a car's tyre data is known. Camber thrust and the relaxation length work as with the old curve. `OSDS.Vehicle.Model.TyreTmeasy` checks the shape (peak slip angle 6-9 degrees, at least 75 % of the peak at 4 degrees, load saturation, combined slip, a locked wheel at the sliding force).

`stability_control` (ESC) is on for every car here from model year 2012 on (the Mid-Engine V8, Electric Sedan, Family Minivan, Compact SUV and Biggie), as US law has required since then, with `esc_understeer_deg_per_g` the car's own linear understeer gradient from the step-steer bench (its reference yaw-rate model, as a maker calibrates it). How it works and the FMVSS 126 sine-with-dwell bench: [2.0.4 notes](../release/notes/2.0.4.md). The player can switch it off in the pause menu.

**New in 2.1.**

- `tyre_pressure_psi` `[front, rear]`: the cold pressure on the door sticker (the stock value the tuning menu starts from). Grip scales with the pressure's distance from that reference as measured tyres do, 1 - 0.168 dp + 0.281 dp², dp the fractional change, held to 0.85-1.10 (`OsdsDynamics::TyrePressureGripScale`); the player tunes 18-40 psi per axle.
- `parking_brake_type`: `lever` (default), `foot` or `electric`. Lever and foot brakes ramp onto the rear wheels in about 0.15 s, press the automatic clutch and hold stability control off while pulled, so a handbrake turn works; an `electric` brake (Mid-Engine V8, Electric Sedan) applies all four service brakes gently instead, as the real cars do. Bench: `OSDS.Vehicle.HandbrakeTurn.<id>`.
- `exhaust_pops`: 0-1, overrun crackle of a modified exhaust in the four-cylinder voice (0 on every stock car).
- `target_0_60_rollout`: true when the 0-60 target was timed with a drag strip's 1 ft rollout (Car and Driver's method); the bench then compares its rollout time.

`abs_enabled` and `traction_control` are on only for cars that had them: ABS on the four modern cars (Mid-Engine V8, Electric Sedan, Family Minivan, Compact SUV) and Green Bean, the lowered 2001 roadster; traction control on the four modern cars. The 1999 and stock 2001 Roadster and the Sixties Convertible have neither. ABS modulates each wheel's brake pressure about the tyre's peak slip. Traction control cuts engine or motor torque to hold the most-slipping driven wheel at the same peak slip (`tc_target_slip` overrides it): it reads the slip through a 20 ms filter and a slew limit, acts proportional (0.15) plus integral (`tc_gain`, 3/s) on the error, holds its state through a gear change, does not wind up while the clutch slips at its capacity, and moves the cut no faster than an engine can (off within 50 ms, back on over 0.15 s). Targets past the peak (1.15 or 1.3 ×) oscillated. Three checks in the default suite guard this: `checks/TractionControlCheck.gd` (torque factor and driveline torque during a full-throttle launch and a power-on corner exit; fails on a burst of 6 or more reversals of 5 % lasting 0.5 s or more), `checks/CombinedSlip.gd` (braking while cornering at 35 % and 70 % of the skidpad target, compared with main's numbers; fails when a car without ABS gains more than 3 %) and `checks/AbsReverse.gd` (ABS stops forwards and in reverse from 6 m/s).

A clutch, torque converter or dual clutch couples the engine to the driven wheels with a torque proportional to their speed difference. The coupling is now limited to the torque that closes the gap in one force substep: in low gears with the tyres at their limit the wheels reflect so little inertia that the explicit coupling overshot, and on main the clutch torque alternated sign for 2.2 s in the launch of the (since retired) front-drive Kestrel S and 1.75 s in the Mid-Engine V8's (`TractionControlCheck -- --all-cars`). A dual clutch changes gear without interrupting the drive.
