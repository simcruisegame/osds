# Porsche 911 Carrera S coupe (992.1), US 2020, 8-speed PDK

Scope: 2020 US Carrera S coupe, rear drive, 8-speed PDK, steel brakes, standard PASM and no rear-axle steering. Main sources are the Porsche US and EU technical data sheets. The CarTrack references come from instrumented tests of two differently equipped Carrera S coupes.

Labels: **M** = measured (magazine instrumented test), **P** = published maker spec, **S** = secondary (dealer, catalogue, database, forum), **E** = estimate.

## Mass and dimensions
- Curb mass 3,382 lb = 1534 kg, PDK (P, [Porsche 2020 911 Carrera S/4S US specifications](https://newsroom.porsche.com/dam/jcr:d5712d5c-b376-41d9-8201-09731162e143/2020_911_Carrera_S_and_911_Carrera_4S_US_specifications.pdf.PDF)). EU DIN unladen 1515 kg (P, [Porsche EU technical data](https://media.autoprove.net/wp-content/uploads/2019/05/99e50eae23b78195f3e8a93327326a36.pdf)).
- Weight split 38/62 front (E). Porsche publishes none; a forum reading gives 38/62 ([911UK](https://911uk.com/porsche/weight-distribution-front-rear-on-different-911-gt-gens.119203/latest), S).
- Wheelbase 2450 mm; track 1589 front, 1557 rear; length 4519, width 1852, height 1300 mm (P, both sheets).
- CG height 0.46 m (E): 0.355 x 1.300 m roof height.
- Inertia [2830, 2900, 755] kg m2 (E): the mini15s mass-normalised radii of gyration scaled to 1534 kg, 4.519 m and 1.852 m. The rear engine makes real yaw and pitch higher (lower bound).

## Engine 9A2 Evo (3.0 L twin-turbo flat six)
- US rating 443 hp at 6500 rpm, 390 lb-ft at 2300-5000 rpm, maximum engine speed 7500 rpm (P, US sheet). EU: 331 kW (450 PS), 530 N m (P).
- Power check: 530 N m x 5000 rpm = 277 kW; 486 N m x 6500 rpm = 331 kW. Both match.
- Curve (rpm: N m): 1000:260, 1500:380, 2000:490, 2300:530, 5000:530, 5500:525, 6000:515, 6500:486, 7000:445, 7500:400. Plateau and 6500 rpm point P; the rest E, no point above 331 kW.
- Idle 700 rpm (E). Fuel cut 7500 rpm (P, maximum engine speed).
- Engine braking (E, Heywood ch. 13, mini15s method scaled to 2.98 L): FMEP 1.9 bar gives 45 N m friction at 3000 rpm; PMEP 0.7 bar gives 17 N m pumping.

## Driveline
- PDK ratios 4.89 / 3.17 / 2.15 / 1.56 / 1.18 / 0.94 / 0.76 / 0.61; reverse 3.99 (EU) or 3.96 (US sheet) (P).
- Final drive 3.12 (P, EU sheet "rear axle ratio"). The US sheet prints 3.39 with a 0.92 constant ratio; 3.39 x 0.92 = 3.12, so they agree.
- Clutches: 8.7 in and 6.6 in diameter (P, US sheet). Capacity 800 N m (E, 1.5 x peak torque). Shift time 0.08 s (E).
- mph per 1000 rpm on the rear 305/30 R21 (rolling radius 0.347 m, E): 5.3 / 8.2 / 12.1 / 16.7 / 22.1 / 27.8 / 34.3 / 42.8. 2nd runs out at 62 mph at 7500 rpm, so 0-60 needs only the 1-2 shift.
- Differential: PTV Plus: electronic rear differential lock with variable lock torque plus brake torque vectoring (P, EU sheet). It is standard on the 2020 Carrera S PDK in North America (S, [Porsche Canada finder listing](https://finder.porsche.com/ca/en-CA/details/RE7M77)). The loader has no active lock; bias 3.0 drive and 1.8 coast stand in (E).

## Tyres, brakes, controls
- Tyres: 245/35 ZR20 on 8.5J x 20 ET53 front, 305/30 ZR21 on 11.5J x 21 ET67 rear (P). The loader takes one size: use the rear (driven) size and axle_grip [0.95, 1.0] for the front (E).
- Placard 36 psi front, 45 psi rear (S, [tirepressure.com](https://tirepressure.com/2020-porsche-911-tire-pressure)). Read a real label: Porsche also prints "comfort" pressures.
- Brakes: 350 x 34 mm front with six-piston monobloc calipers, 350 x 28 mm rear with four-piston monobloc calipers, vented and drilled (P).
- Brake torque at full pedal: 2800 N m front, 2000 N m rear per wheel (E). Front force share 0.60 (front rolling radius 0.330 m, rear 0.347 m).
- Ideal front share (h 0.46 m, L 2.45 m, 38 % front): 0.47 at 0.5 g, 0.53 at 0.8 g, 0.57 at 1.0 g, 0.58 at 1.06 g. The fronts lock first at every level; EBD adds rear at low g.
- PSM (stability control) with ABS is standard (P).
- Parking brake: electric (P, EU sheet). Torque 1500 N m (E).

## Steering and suspension
- Electromechanical steering, variable ratio 15.0:1 on centre, about 12.25:1 near lock (P; end value from the 992.2 sheet). Turning circle 11.2 m = 36.8 ft (P).
- Lock check: an 11.2 m circle with a 2.45 m wheelbase gives 26 deg outer and 35 deg inner, mean 31 deg. With a mean ratio near 13.3:1 that is 2 x 31 x 13.3 / 360 = 2.3 turns (E).
- Front MacPherson strut, rear five-link, anti-roll bars both ends, PASM adaptive dampers (P). Springs and bars not published; wheel rates 29.1 kN/m front and 60.9 kN/m rear (E, for 1.7 and 1.9 Hz).
- Caster 8 deg, camber -0.8 deg front and -1.5 deg rear (E).

## Aero
- EU: Cd 0.29, A 2.07 m2, CdA 0.600 m2 (P). US sheet: Cd 0.31 (P), CdA 0.64 m2. Use 0.62 m2 (E, midpoint)
- Top-speed check at 308 km/h: drag takes 236 kW and rolling resistance 16 kW. The wheels get about 298 kW, so the claim is consistent.

## CarTrack references

| Configuration | Mass | Chassis and tyres | Results |
| --- | ---: | --- | --- |
| OSDS draft, US-spec 8-speed PDK | 3,382 lb published | Steel brakes, standard PASM, no rear-axle steering. One shared 305/30R21 geometry with a front grip multiplier. PTV Plus represented by drive and coast bias. | 3.38 s with rollout (3.74 s from rest), 146.8 ft, 0.959 g at `3cef2de`. |
| Car and Driver PDK coupe, Germany | 3,395 lb tested | European engine with particulate filters, carbon-ceramic brakes, rear-axle steering, Pirelli P Zero PZ4 NA1 245/35ZR20 front and 305/30ZR21 rear. | 3.0 s to 60 mph at a reported 5,000 rpm launch, 140 ft from 70 mph. The facility had no skidpad. [Test](https://www.caranddriver.com/reviews/a28352278/2020-porsche-911-carrera-s-by-the-numbers/) |
| Car and Driver 7-speed manual coupe, US | 3,317 lb tested | Steel brakes, 0.4-in-lower Sport PASM, rear-axle steering, mechanical rear LSD with brake-based vectoring, same PZ4 NA1 sizes. | 3.6 s to 60 mph with 1 ft rollout, 136 ft from 70 mph, 1.06 g on the 300-ft skidpad. [Test](https://www.caranddriver.com/reviews/a32903971/2020-porsche-911-carrera-s-manual-by-the-numbers/) |

MotorWeek also measured 3.0 s in a rear-drive PDK Carrera S with steel brakes and Sport PASM. Porsche lists 3.5 s for the Carrera S PDK and 3.3 s with Sport Chrono. [MotorWeek test](https://motorweek.org/road_tests/2020-porsche-911-carrera-s/) · [Porsche US specifications](https://download.newsroom.porsche.com/dam/jcr%3Ac96d5ec7-0422-48c9-941a-216511da809c/2020_911_Carrera_S_and_911_Carrera_4S_PDK_and_manual_transmission_US_specifications.pdf)

The current Bench compares 3.00 s with rollout, 136 ft and 1.06 g, with bands of 0.15 s, 5 ft and 0.02 g. Treat the brake and skidpad numbers as configuration-mismatched references. The PDK stop is a separate comparison with different brakes. A grip increase based on the manual result alone would also absorb the effects of Sport PASM, rear steering, mass and differential differences.

## Launch RPM check

The smallest directly sourced input difference was launch RPM. The Car file requests 4,500 rpm and the PDK road test reported 5,000 rpm. Using the same 360 Hz CarTrack, changing only the launch value produced the following results.

| Case | 0–60 mph, rollout / rest | 70–0 mph | Skidpad | Result |
| --- | ---: | ---: | ---: | --- |
| 4,500 rpm control | 3.38 / 3.74 s | 146.8 ft | 0.959 g | All three outside band |
| 5,000 rpm | 3.38 / 3.74 s | 146.8 ft | 0.959 g | All three outside band |

The control repeated the archived `porsche-cartrack-max-omega.log` at its reported precision. The available Windows binary did not register `OSDS.Vehicle.CarTrack.porsche992`. The A/B ran via `OSDS.Vehicle.CarTrack.nb2001` using a temporary copy of the Porsche Car file with its ID changed to match the existing test. The fixture was restored after the runs. Command: `powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Tier fast -Filter OSDS.Vehicle.CarTrack.nb2001 -NoBuild -Slots 1`. The two raw logs are `Saved/PorscheAudit/porsche-nb2001-fixture-4500.log` and `Saved/PorscheAudit/porsche-nb2001-fixture-5000.log` in the physics worktree.

The archived trace shows a second upshift before 60 mph. The current shift controller reads driven-wheel speed, including tyre slip, and can request an upshift near the fuel cut. At 7,300 rpm the published second gear and final drive give 60.0 mph with the estimated 0.347 m rolling radius at zero slip, or 56.6 mph with 6% slip. The solver uses the nominal free radius of 0.3582 m, giving 61.9 mph at zero slip or 58.4 mph with 6% slip. The test article gives no shift-speed or slip trace. The next comparison should log shift reason, driven-wheel speed and body speed alongside traction-control reduction before changing the shift map or grip.

## Tyre fit (2026-11-29)

The CarTrack bench at `6ecd6a1` plus the model fit reproduced the draft result: 3.38 s with rollout, 146.8 ft, 0.959 g. Traces (OSDS_BENCH_TRACE=1) showed three causes:

- The 70-0 stop is grip-limited: ABS holds all four tyres at their peak slip (k -0.11 front, -0.14 rear) and the car decelerates at about 1.11 g. 136 ft needs about 1.20 g.
- The skidpad is front-limited: front slip angle 12.7 deg against 4.9 deg rear, well past the front peak. The inside front tyre carries only 0.8 kN. The 0.95 front axle_grip made it worse. The front tyre is narrower (245 against 305 mm), but it also carries less load (38 % of the load on 45 % of the tread width), so at equal load per width it loses only a few per cent (E).
- The launch loses time to traction control at a 0.10-0.15 slip ratio in 1st, a wheelspin spike at the 1-2 shift (slip 0.44) and a 2-3 shift at 55 mph before 60 mph.

Fit (E, all grip levels): `tmeasy_peak_mu_x` 1.15 to 1.25, `tmeasy_peak_mu_y` 1.12 to 1.22, both sliding values 0.90 to 0.98, front `axle_grip` 0.95 to 0.98. These are plausible levels for a max-performance summer tyre such as the P Zero PZ4, but no tyre test was read; they are fitted to the measured targets.

| Case | 0-60 mph, rollout / rest | 70-0 mph | Skidpad |
| --- | ---: | ---: | ---: |
| Draft | 3.38 / 3.74 s | 146.8 ft | 0.959 g |
| Fit (in the Car file) | 3.13 / 3.47 s | 134.1 ft | 1.065 g |
| Fit, front bar 20 kN/m | 3.13 / 3.47 s | 134.1 ft | 1.080 g |
| Fit, peak slip x 0.10 | 3.08 / 3.43 s | 133.0 ft | 1.064 g |

All of the fit rows are inside the bands (0.15 s, 5 ft, 0.02 g). The front bar and peak slip were not changed: they did not move a target out of its band and they are also estimates.

PSM: with the new grip the car's own understeer gradient is about 1.0 deg/g (StepSteer at 79.7 km/h: 2.32 deg road wheel against 1.72 deg neutral at 0.60 g). The draft reference of 1.5 deg/g made PSM act in an ordinary 0.4 g step steer, so `esc_understeer_deg_per_g` is now 1.0. Sine with dwell, PSM on: 3.37 m lateral, 0 % yaw left at 1.75 s (FMVSS 126: at least 1.83 m and at most 20 %). PSM off it spins, which the bench reports but does not gate.

Top speed on the pad: 196.3 mph in 6th (Porsche: 191 mph, 308 km/h). Passing (logged only, no sourced figure): 30-50 mph 1.34 s, 50-70 mph 1.78 s.

## Open items

- Weight split, door placard, lock-to-lock turns and the US/EU Cd difference.
- A measured 70–0 mph and 300-ft skidpad result for a steel-brake PDK coupe with standard PASM and no rear steering.
- Staggered axle geometry, anti-dive/anti-squat and PTV Plus. Rear-axle steering is outside the #35 scope.

```json
{
 "_comment": "2020 Porsche 911 Carrera S coupe (992.1, US), 3.0 L twin-turbo flat six, 8-speed PDK, rear-wheel drive, PTV Plus. Draft from lab/cars/porsche992-research.md; model fields (model_scene, rig, collision, mount) come from the fit.",
 "id": "porsche992",
 "name": "911 Carrera S",
 "make": "Porsche",
 "body": "coupe",
 "seats": 4,
 "mass_kg": 1534.0,
 "front_weight": 0.38,
 "cg_height_m": 0.46,
 "inertia": [2830, 2900, 755],
 "wheelbase_m": 2.45,
 "track_front_m": 1.589,
 "track_rear_m": 1.557,
 "tire_width_m": 0.305,
 "tire_aspect_ratio": 0.30,
 "rim_in": 21.0,
 "axle_grip": [0.95, 1.0],
 "tyre_pressure_psi": [36.0, 45.0],
 "tyre_model": "tmeasy",
 "tmeasy_peak_mu_y": 1.12,
 "tmeasy_slide_mu_y": 0.9,
 "tmeasy_peak_mu_x": 1.15,
 "tmeasy_slide_mu_x": 0.9,
 "load_sensitivity": 0.1,
 "drag_area_m2": 0.62,
 "unsprung_corner_kg": 44.0,
 "wheel_rate_n_m": [29100, 60900],
 "bar_rate_n_m": [26000.0, 18000.0],
 "damper": ["ratio", "ratio"],
 "damper_ratio_rebound": [0.55, 0.55],
 "damper_ratio_compression": [0.35, 0.35],
 "static_camber_deg": [-0.8, -1.5],
 "caster_deg": 8.0,
 "toe_per_wheel_deg": 0.05,
 "steering_turns_lock_to_lock": 2.3,
 "parking_rack_deg": 35.0,
 "road_reference_deg": 31.0,
 "brake_front_nm": 2800.0,
 "brake_rear_nm": 2000.0,
 "parking_brake_nm": 1500.0,
 "parking_brake_type": "electric",
 "abs_enabled": true,
 "traction_control": true,
 "stability_control": true,
 "esc_understeer_deg_per_g": 1.5,
 "engine": "combustion",
 "aspiration": "turbo",
 "torque_curve": [[1000, 260], [1500, 380], [2000, 490], [2300, 530], [5000, 530], [5500, 525], [6000, 515], [6500, 486], [7000, 445], [7500, 400]],
 "torque_past_curve_nm": 330.0,
 "engine_friction_nm": 19.4,
 "engine_friction_per_rpm": 0.0085,
 "engine_pumping_nm": 12.7,
 "engine_pumping_per_rpm": 0.0013,
 "idle_rpm": 700.0,
 "fuel_cut_rpm": 7500.0,
 "max_gear_rpm": 7400.0,
 "engine_inertia": 0.16,
 "transmission": "dct",
 "gears": [4.89, 3.17, 2.15, 1.56, 1.18, 0.94, 0.76, 0.61],
 "reverse_ratio": 3.99,
 "final_drive": 3.12,
 "driveline_efficiency": 0.9,
 "shift_seconds": 0.08,
 "upshift_rpm": 7300.0,
 "downshift_rpm": 2500.0,
 "launch_control_rpm": 4500.0,
 "clutch_capacity_nm": 800.0,
 "clutch_back_nm": 750.0,
 "layout": "rwd",
 "rear_diff_bias": 3.0,
 "rear_diff_coast_bias": 1.8,
 "target_0_60_s": 3.0,
 "target_0_60_rollout": true,
 "target_70_0_ft": 136.0,
 "target_skidpad_g": 1.06,
 "sources": {
  "mass": "3,382 lb PDK (Porsche 2020 US spec sheet); DIN 1515 kg (EU sheet). Split 38/62 and CG 0.46 m are estimates.",
  "engine": "Porsche: 443 hp at 6500 rpm, 390 lb-ft at 2300-5000 rpm, 7500 rpm maximum. Curve outside the plateau is an estimate.",
  "gearing": "PDK ratios and 3.12 rear axle ratio (EU sheet; US sheet 3.39 x 0.92 constant = 3.12). Reverse 3.99 EU, 3.96 US.",
  "brakes": "350 x 34 mm 6-piston front, 350 x 28 mm 4-piston rear (Porsche). Torques are estimates; front share 0.60 stays above the ideal up to 1.06 g.",
  "diff": "PTV Plus electronic rear lock with brake vectoring (Porsche EU sheet; standard on the North American Carrera S PDK, secondary). Bias 3.0/1.8 stands in.",
  "steering": "15.0:1 on centre to about 12.25:1, 11.2 m circle (Porsche). 2.3 turns is an estimate.",
  "aero": "EU Cd 0.29 x 2.07 m2 = 0.600; US Cd 0.31. 0.62 m2 is the midpoint.",
  "tyre_pressure": "36/45 psi for 245/35ZR20 and 305/30ZR21 (tirepressure.com, secondary). Staggered tyres: rear size in the file, axle_grip for the front.",
  "calibration": "Car and Driver: 3.0 s 0-60 from the German PDK car; 136 ft 70-0 and 1.06 g from the US manual car. See the CarTrack references above for test equipment and limits.",
  "estimates": "Weight split, CG, inertia, springs, bars, dampers, alignment, brake torques, clutch, shift time, diff bias, ESC gradient, tyre curve, axle_grip.",
  "research": "lab/cars/porsche992-research.md"
 }
}
```
