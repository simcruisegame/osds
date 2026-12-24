# Slide Dish: where the driving figures come from

Slide Dish is OSDS's own generic professional drift car: no maker, no badge, no real series, team or sponsor. It is not a copy of one car and is not linked to anybody.

## In short

- A sports coupe of the early 2000s in size, rebuilt the way the top US drift cars are: lowered, over-fenders, splitter, side skirts, tall wing, cage, one seat.
- 1,315 kg with the driver, a 3.0 L turbocharged inline six of about 990 hp, a four-speed manual, rear drive.
- Both rear wheels turn as one, the front wheels turn 62 degrees, and the hand brake locks the rear wheels.
- No ABS, no traction control, no stability control.
- Not driven in the game yet. The numbers below were checked in a bench outside the game that runs the game's own vehicle code.

## The numbers

| What | Value | Where it comes from |
|---|---|---|
| Mass, ready to drive with driver | 1,315 kg (2,900 lb) | Published rules 2026: 2,900 lb allows a rear tire up to 280 mm measured [1] |
| Weight on the front wheels | 51.5 % | Estimate; published examples 51 % [5] and 50 % [7] |
| Wheelbase | 2.731 m | Published size of the base class of car [7] |
| Track front, rear | 1.62, 1.64 m | Estimate; the road car has 1.508 and 1.525 m [7] |
| Body, road car | 4.49 x 1.78 x 1.37 m | Published [7]; with over-fenders 1.90 to 1.94 m wide (estimate) |
| Centre of mass, inertia | 0.45 m; pitch 2,050, yaw 2,250, roll 470 kg m2 | Estimate |
| Engine | 3.0 L inline six, 31 psi, about 990 hp at 8,000 rpm at the crank | 860 hp at the wheels at 8,000 rpm, or 946 at 8,600 with a bigger turbo, are published [3]; a driveline of 0.87 is an estimate |
| Peak torque | 1,000 N m at 5,500 rpm | Estimate from the published power and boost |
| Boost | starts 2,800, full 4,800 rpm, lag 0.35 s | Estimate |
| Gears | 2.43, 1.61, 1.23, 1.00, reverse 2.35 | Published ratios of a racing four-speed [11] |
| Final drive | 4.11 | Estimate. Teams swap the gears of a quick-change axle for each track |
| Rear axle | spool | Published cars use a spool or a tight limited-slip unit in a quick-change axle [4] [5] |
| Steering lock | 62 degrees | Published kits: over 60 degrees [8]; one professional car nearly 70 [4] |
| Steering wheel | 3.1 turns lock to lock, 9.0 to 1 | Turns published for one kit [9]; ratio calculated |
| Ackermann | 0.05, almost parallel | Kits go from near parallel to a few percent [8] |
| Springs at the wheel | 90 front, 42 rear N/mm | Coils of 10 and 8 kg/mm, inside published ranges [10]; motion ratios are estimates |
| Camber | -5 front, -0.5 rear degrees | Inside published setup guides [10] |
| Tires | 255/40R18 front, 285/35R18 rear, 200 treadwear | The rear size is on the published tire list [1]; the front size is an estimate |
| Rim widths | 9.5 and 11 in | Estimate |
| Tire pressure | 30 front, 24 rear psi | Published advice: 28 to 32 hot, low 20s at the rear with big power [12] |
| Tire grip | 1.18 peak, 1.02 sliding | Estimate |
| Hand brake | 2,800 N m a rear wheel | Estimate: 2.5 times what locks the tire. It has its own rear calipers [4] |
| Brakes | 2,300 front, 1,000 rear N m a wheel | Estimate |
| Drag and downforce | 0.90 m2; 0.15 front, 0.45 rear m2 | Estimate |
| Speed at the fuel cut | 66, 100, 131, 161 mph in gears 1 to 4 | Calculated |

### Weight and tire rules

The published rules tie the width of the rear tire to the weight of the car: 2,700 lb 260 mm, 2,800 lb 270, 2,900 lb 280, 3,000 lb 290, 3,100 lb 300, 3,200 lb 310, 3,300 lb 320, 3,400 lb 330 [1] [2]. Lighter than 2,700 lb and heavier than 3,400 lb is not allowed. The car is weighed with its driver.

The same rules:

- Tires of 200 treadwear or more; rear tires for 18 inch wheels.
- The driver works the clutch by foot and each shift by hand. No automatic, no dual clutch, no paddles.
- The rear axle has one speed. The final drive and the engine are free. Only the rear wheels drive.
- The second brake works on the rear wheels only.
- Steering parts are free. The road car's subframes and mounting points stay.
- Cage of steel tube, at least 1.5 in wide with a 0.095 in wall. Bash bars of hollow tube, 1 to 1.75 in, wall 0.063 to 0.125 in, hidden behind the bumper covers.
- Over-fenders, side skirts and wings are allowed. The only upright parts a wing may add are two stands and two end plates, each at most 12 x 16 in.
- No carbon brake discs. Wheels of aluminum or steel, no center lock.

## What the bench shows

The bench is a small program outside the game. It runs the game's own vehicle code, unchanged, on a flat dry pad. On cars with known results it is close: the 1999 roadster 7.88 s, 173.5 ft and 0.903 g (in the game 7.96 s, 173.1 ft, 0.892 g); the 911 133.0 ft and 1.077 g (133.4 ft, 1.076 g).

- 0 to 60 mph 5.5 s with a simple throttle foot (it is all wheelspin), 70 to 0 mph 162 ft, 1.05 g on the skidpad.
- Steady slides:

| Speed | Slide angle | Counter-steer | Throttle | Gear | Radius | Side force | Smoke power, each rear tire |
|---|---|---|---|---|---|---|---|
| 36 mph | 29 | 20 | 52 % | 1 | 26.4 m | 0.99 g | 39 kW |
| 37 mph | 39 | 32 | 57 % | 1 | 28.5 m | 0.96 g | 60 kW |
| 45 mph | 29 | 22 | 55 % | 2 | 41.9 m | 0.98 g | 48 kW |
| 46 mph | 40 | 34 | 61 % | 2 | 46.2 m | 0.95 g | 77 kW |
| 45 mph | 51 | 46 | 100 % | 2 | 46.9 m | 0.87 g | 127 kW |
| 57 mph | 30 | 24 | 58 % | 2 | 67.7 m | 0.96 g | 60 kW |
| 57 mph | 41 | 36 | 72 % | 2 | 74.4 m | 0.90 g | 104 kW |
| 68 mph | 31 | 25 | 63 % | 3 | 100.2 m | 0.95 g | 75 kW |
| 68 mph | 42 | 38 | 79 % | 3 | 109.2 m | 0.85 g | 137 kW |
| 57 mph | 52 | 47 | 100 % | 3 | 82.3 m | 0.80 g | 146 kW |
| 82 mph | 31 | 27 | 70 % | 4 | 150.8 m | 0.90 g | 101 kW |
| 76 mph | 42 | 39 | 80 % | 4 | 148.1 m | 0.80 g | 161 kW |

The angle stayed within about half a degree in these runs. The steering never reached its stop. Below about 30 mph the test driver could not hold a steady large angle.

- Starting a slide: a practiced test driver with a real steering wheel started it with the hand brake, a clutch kick or full throttle at 36, 47 and 63 mph, and held it to the end of a 12 second run in 168 of 180 tries. The hand brake at 63 mph was the hardest (13 of 20).
- With a stick or keys the test driver could not hold a slide with the game's steering as it is now (1 of 180, and 0 of 180). The lowered 2001 roadster gave the same result (0 of 180 each), so this is the game's steering help, not this car.

## Not known

- No published test of such a car (0 to 60, braking, skidpad) was found.
- No published figure was found for the final drive, the torque of the hand brake, the grip of a hot 200-treadwear tire in a long slide, or the height of the centre of mass.
- Real rear tires last about two runs [6]. Here they last about 20 minutes of full smoke, on purpose.

## Sources

1. Top US drift series, technical rules 2026: https://www.formulad.com/rulebook/2026%20Formula%20Drift%20PRO%20Technical%20Regulations%20V1.1.pdf
2. The same rules, 2024 (web.archive.org copy).
3. Engine and gearbox of a professional coupe of this size: garrettmotion.com, newsroom.
4. Another one: pasmag.com and motoiq.com.
5. A professional drift coupe on the scales, with its engine and axle: dsportmag.com.
6. Tire use in a professional team: thedrive.com.
7. Size and weight of the base class of car: auto-data.net, carsales.com.au, cararac.com, and the maker's own training book on the running gear (track, turning circle 11.0 m).
8. Steering kits: driftworks.com, drifthq.com, usa.wisefab.com.
9. Turns lock to lock of one kit: ls1tech.com.
10. Springs and alignment: suspensionsecrets.co.uk, hpacademy.com, driftworks.com forum.
11. Gear ratios: richmondgear.com, four-speed racing gearbox.
12. Tire pressure: motoiq.com, "Basic Drift Chassis Setup Part 2".
