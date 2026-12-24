# Wrenlow (ecross24): where the driving figures come from

The Wrenlow is OSDS's own generic electric crossover: no maker, no badge, and a body, wheels and cabin of our own. Its driving figures are the published figures of one production car, the 2024 Ford Mustang Mach-E Premium eAWD with the extended range battery. The car is not a copy of that car and is not linked to its maker.

Labels: **P** published by the maker or the EPA, **M** measured by a named tester, **S** secondary source, **D** derived from the others, **E** estimate.

## Sizes and mass

| Item | Value | Label | Source |
|---|---|---|---|
| Wheelbase | 2,984 mm (117.5 in) | P | 1 |
| Length, width, height | 4,714 x 1,882 x 1,623 mm | P | 1 |
| Track, front / rear | 1,613 / 1,610 mm | P | 1 |
| Ground clearance | 147 mm (5.8 in) | P | 1 |
| Curb mass | 2,159 kg (4,759 lb) | P | 1; the sheet's text gives the masses as a list, and the row was matched by order. The EPA's test weights (5,000 lb for this car, 5,250 lb for the smaller-battery all-wheel-drive car) agree with that order |
| Mass in the file | 2,234 kg | E | curb plus a 75 kg driver |
| Front share | 48.8 % | M | 3: 1,065.5 kg of 2,183.5 kg; the report does not state the battery |
| Center of gravity height | 0.50 m | E | battery in the floor; the low rollover risk (4) points the same way |
| Inertia | 4,303 / 4,393 / 1,124 kg m2 | E | size and mass, the formula of the other cars |

## Motors, gears, battery

| Item | Value | Label | Source |
|---|---|---|---|
| Power, both motors | 272 kW (365 hp) | P | 1 |
| Torque, both motors | 678 N m (500 lb-ft) | P | 1 |
| Rear-drive car, same battery | 216 kW, 525 N m | P | 1 |
| Front motor | about 153 N m, 56 kW | D | the difference; assumes the same rear motor output in both cars |
| Front drive share | 0.23 | E | from that difference |
| Gear ratio | 9.72 | P | 2; the list gives one ratio. Each motor's own ratio in 2024 was not found |
| Top speed | 180 km/h (112 mph) | S | 5, 6 (2020 and 2021 cars and a 2024 table); Car and Driver measured 114 mph in 2021 |
| Usable battery | 91 kWh, 300 miles EPA | P | 1; not used by the game |
| Regeneration | 150 N m, 97 kW at 60 mph | E | 8: an owner read about 95 kW at most |
| Driveline efficiency | 0.95 | E | as the other electric car |

The 2024 car has a new rear motor (7). The older car (346 hp, 428 lb-ft) and the 2025 car (370 hp) have other figures and are not used.

## Tests used as targets

| Item | Value | Label | Source |
|---|---|---|---|
| 0-60 mph | 4.1 s with one foot of rollout | P | 1: the maker's claim |
| 70-0 mph | 165 ft | M, other year | 9: Car and Driver, 2021 Premium all-wheel drive, same tire size |
| Skidpad | 0.85 g | M, other year | 9 |

No road test of the 2024 Premium was found. A table lists a 2025 one at 4.1 s and 13.0 s at 104.4 mph (10).

## Road load

EPA 2024 test car list (2), all-wheel-drive extended range: test weight 5,000 lb, target coefficients A 34.24 lbf, B 0.2943 lbf/mph, C 0.01847 lbf/mph2. Fitted from 15 to 70 mph with 0.76 m2 of drag area: rolling coefficient 0.0076 and 0.86 N per m/s. The fit gives 271 N at 50 km/h (certified 272) and 552 N at 100 km/h (certified 551). Drag area: Cd 0.30 (S, 6; not confirmed for this trim) times 2.55 m2 (E).

## Tires, wheels, brakes, steering, suspension

| Item | Value | Label | Source |
|---|---|---|---|
| Tires | 225/55R19 103H all-season, 540 A A | M | 3; 19 in all-season also in 1 |
| Pressure | 270 kPa (39 psi) front and rear | M | 3: the placard |
| Rolling radius | 353 mm | D | 2: 117.5 motor turns a minute per mph, ratio 9.72 |
| Brakes | 362 mm vented, four-piston fixed; 316 mm solid, one-piston sliding | P | 1 |
| Brake torque | 3,500 / 1,900 N m a wheel | E | |
| Steering | 14.6:1, circle 11.6 m (38.1 ft) | P | 1 |
| Turns, lock angle | 2.96, 36.5 degrees | D | from the circle and the ratio |
| Layout | struts in front, multilink behind, hollow bars | P | 1 |
| Spring rates | 205 / 885 lb/in | S | 11: an owners' forum, unconfirmed |
| Wheel rates | 32.4 / 46.4 N/mm, 1.29 / 1.50 Hz | E | assumed motion ratios 0.95 and 0.547 |
| Bars, dampers, roll centers, camber, caster, toe, unsprung mass, wheel inertia | in the file | E | no factory figures found |
| Tire grip | 0.975 along, 0.937 across | E | set to meet the stop and skidpad figures |

## Sound

The voice plays the orders of the motor and its gears: 8, 24 and 48 (four pole pairs), 72 (slots), 31 and 62 (gear mesh).

- Pole pairs, slots and levels are estimates. No published count was found.
- Order 31: an owner of an earlier car measured 1,700 to 1,800 Hz at about 30 mph (12). That is order 29 to 31 at a 9.72 ratio and 31 to 33 at 9.05. The owner suspected the gears or a resonance, so this is an estimate for the 2024 car.
- The maker's artificial sound is not copied. No recording was used.

## Check before the game's bench

A script that follows the game's formulas for a straight line gives, for this file:

| Figure | Script | Target |
|---|---|---|
| 0-60 mph, with rollout | 4.02 s | 4.1 s |
| 70-0 mph | 165 ft | 165 ft |
| Skidpad (steady sum, scaled to the Model 3's 0.88 g) | 0.85 g | 0.85 g |
| Quarter mile | 12.6 s at 109 mph | none; the 2025 car: 13.0 s at 104 mph |
| Top speed | 112 mph | 112 mph |

The quarter mile is too quick at the top: the real car loses power with speed and the game's motor holds it. The game's own bench has not been run.

## The name

Web searches on 2026-12-24 found no car, vehicle brand or tire called Wrenlow. The nearest was a mark called Wrenmor in the vehicle class. This was not a trademark register search.

## Sources

1. Ford, 2024 Mustang Mach-E technical specifications, April 9, 2024: https://media.ford.com/content/dam/fordmedia/North%20America/US/2024/04/09/2024%20Mustang%20Mach-E%20Tech%20Specs.pdf (read in the Internet Archive's copy)
2. EPA, 2024 test car list, "MUSTANG MACH-E AWD EXTENDED": https://www.epa.gov/system/files/documents/2025-05/24-testcar-2025-05.xlsx
3. NHTSA, crash-test report 15044 on a 2024 all-wheel-drive car: https://nrd-static.nhtsa.dot.gov/reports/vehdb/v10000/v15000/v15044R001.pdf
4. NHTSA safety ratings, vehicle 19152, rollover risk 8.6 %: https://api.nhtsa.gov/SafetyRatings/VehicleId/19152
5. Ford of Belgium, 2020 European technical sheet (fordpers.be): 180 km/h, 11.6 m, 14.6:1
6. ArenaEV, 2024 table (its power and torque are the older car's): https://www.arenaev.com/ford__er_awd_2024-specs-672.php ; evkx.net for the drag coefficient
7. The Autopian (theautopian.com) and Ford Authority (fordauthority.com, September 2024) on the new rear motor
8. Owners' readings of regeneration, macheforum.com (unconfirmed)
9. Car and Driver, 2021 Premium all-wheel-drive test, as quoted on macheforum.com, thread 3091
10. https://www.0-60specs.com/ford/mustang-mach-e-0-60-times
11. Spring rates quoted on macheforum.com, seen in search results only
12. https://www.macheforum.com/site/threads/high-pitch-whine.17299/post-858254
