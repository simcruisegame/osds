# Look loop 1: light, sky, haze and grade (2026-12-06)

Target: the launch-video frames (Higgsfield renders of game frames at Ocean Drive and Laguna Seca).
They are a visual target only, never training or fitting data (Higgsfield terms). They stay outside
the repo, in `C:\aiwork\look-lane\hf\`.

## What the gap was

Beside the target, the game frame read cool, grey and flat:
- Cool light. The camera's white balance took nearly all the warmth out of a high sun (5800 K at a
  46 degree sun). The asphalt came out blue-grey: red minus blue was -2.4 on Ocean Drive and -10.7 at
  Laguna Seca. In the realism photographs it is -5 to +10.
- A white glow round a low sun. At Laguna Seca (sun at 22 degrees) it filled about a third of the
  sky, from the strong forward scattering of the aerosol (Mie asymmetry 0.76).
- Washed-out colour where the climate has no fitted look. Only Dfa has a fit (saturation 1.19,
  contrast 1.09 from photographs), so Miami (Am) and Laguna Seca (Csb) stayed at the engine's neutral.

## Sweeps (one parked game per place, chase camera, `-OsdsDriveAB`)

Variants: saturation 1.15, white balance 6500 K, aerosol height 0.3 km, shadow/highlight contrast
0.85/0.9, exposure +0 and -0.3, Mie asymmetry 0.6, and combinations. Every variant cost the same GPU
time: Ocean Drive 21.4 to 21.6 ms, Laguna Seca 17.5 ms (1920x1080 Ultra). Frames:
`C:\aiwork\look-lane\loop1\grid-*.jpg`.

- 6500 K: warm sun, the closest to the target.
- Mie 0.6: the glow round the sun shrank to a halo.
- Exposure 0 or -0.3: a small change. Kept at +0.35, because the realism poses found the game
  darker than the photographs (see `OsdsEnvironment.h`).
- Deeper shadow contrast: not taken (the Owner found the darks too dark on 2026-12-01).
- Aerosol height 0.3 km: a small change, and earlier realism scores were mixed. Kept at 0.45 km.

## What changed (general rules, every place)

| Setting | Before | After | Why |
|---|---|---|---|
| Camera white balance, clear sky (20 / 40 / 60 degree sun) | 5300 / 5800 / 6000 K | 5600 / 6200 / 6500 K | asphalt red minus blue now +3.9 (Ocean Drive) and +2.8 (Laguna Seca), inside the photographs' -5..+10 |
| Mie asymmetry g | 0.76 | 0.7 | the low end of the 0.7 to 0.8 of continental and marine aerosol; 0.6 was tested (estimate between the two) |
| Colour look where a climate has no fit | neutral | `default`: saturation 1.10, contrast 1.045 | the one fitted class moved halfway again toward neutral (estimate) |

`fit_look.py` keeps the `default` entry when it refits the classes.

## Result

GPU time: Ocean Drive 20.5 ms, Laguna Seca 18.3 ms, the same as the variants above (no cost).

Trios (3.0 | now | target): `C:\aiwork\look-lane\trios\loop1-ocean.jpg`, `loop1-laguna.jpg`.

Limits:
- The cameras do not match the target shots. `-OsdsStart` puts the car on the nearest road that has
  800 m ahead (65 to 79 m from the point). At Laguna Seca that was a public road beside the track.
  The next loop needs a camera that goes to an exact pose.
- Most of the remaining gap is not light. It is the sky (cumulus versus a near-clear sky), ground
  cover (dry grass, dirt, tyre rubber), trees and facades. Those are the next loops.
