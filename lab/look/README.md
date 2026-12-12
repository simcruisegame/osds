# Look lab: light, sky and colour (2026-12-06)

The Owner wants frames as good as the Higgsfield launch-video shots, in real time on the RTX 2070 Super Max-Q. This folder holds the work toward that. The Higgsfield frames are a visual target only. Their terms forbid training on their output, so nothing here learns from them.

| File | What |
|---|---|
| [fit_look.py](fit_look.py) | Fits the per-climate colour look (`data/look/looks.json`) from realism captures and their licensed photographs |
| [neural-filter.md](neural-filter.md), [neural_filter_cost.py](neural_filter_cost.py) | Cost test of a small real-time image filter (ONNX Runtime + DirectML, the runtime of UE NNE) |
| [dlss5.md](dlss5.md) | DLSS 5 status: partner-only, nothing we may ship |
| [repaint_views.py](repaint_views.py), [`data/look/composite-rules.json`](../../data/look/composite-rules.json), [baked-ai-detail.md](baked-ai-detail.md) | Offline repaint of game views per surface rule with an open model, for baking detail (first test at Laguna Seca) |

## Why the frame looked pale and flat

I measured the light and sky settings one by one with `-OsdsDriveAB`, which takes each variant from the same chase camera behind the Miata on Ocean Drive and times it on the GPU for 10 s. Each knob cost 0 ms: the frame stayed about 19.7 ms at Ultra.

- **Grey sky.** The aerosol (Mie) haze sat in a 0.7 km layer and greyed the whole dome. The sky pixels came out at about RGB 116,134,149. With the layer at 0.1 km they came out at 91,124,151, a clear blue. Multi-scattering, white balance, clouds and saturation changed it little.
- **Flat light.** Local exposure squashed the bright end to 0.55. Sunlit walls and roads came out near the sky's grey, and shade was lifted toward mid grey.

## What changed (general, every place and hour)

| Setting | Before | After | Source |
|---|---|---|---|
| `HighlightContrast` (local exposure, clear day) | 0.55 | 0.8 | sweeps below |
| `osds.Look.ShadowContrast` | 0.55 | 0.7 | sweeps below |
| `AerosolScaleHeightKm` | 0.7 | 0.45 | sweeps below; 0.45 sits between two measured points (estimate) |
| `ExposureCompensation` | +0.2 | +0.35 | sweeps below; the midpoint of +0.2 and +0.5 (estimate) |

The aerosol amount itself still comes from the weather data or the visibility (Koschmieder, extinction = 3.912 / V). Only the height of the layer changed.

### Realism scores (lab/realism/score.py, out of 100)

| Variant | lummus | detroit | nyc | plains | nebraska | chicago | mean |
|---|---|---|---|---|---|---|---|
| base (old values) | 46.1 | 39.9 | 34.1 | 59.7 | 56.1 | 40.7 | 46.1 |
| contrast 0.8/0.7 | 47.3 | 39.8 | 33.6 | 61.9 | | | |
| contrast + haze 0.3 km | 50.6 | 39.8 | 33.6 | 56.2 | | | |
| contrast + haze 0.45 km, EV +0.2 | 49.3 | 42.9 | 33.6 | 58.6 | 59.7 | 42.2 | 47.7 |
| contrast + haze 0.45 km, EV +0.5 | 47.5 | 44.2 | 32.8 | 63.6 | 63.8 | 39.9 | 48.6 |

The +0.5 exposure washed out the Lummus promenade, so the default is +0.35. Each score comes from one frame per pose, so expect about ±2 points of noise.

## Colour look per climate

`fit_look.py` compares each realism capture with its photograph in CIELAB and measures three things:
- the chroma ratio, which sets saturation;
- the L* spread ratio, which sets contrast;
- the a\*/b\* offset of neutral pixels, which sets the gain.

It takes the median over the poses of one Köppen class and moves it halfway toward neutral (shrink 0.5). It writes nothing for a class with fewer than two photographed poses, because one photo records its weather and camera rather than its climate.

The game folds the look into the colour grading (`ColorSaturation`, `ColorContrast`, `ColorGain`). That becomes part of the tone-mapping LUT the engine builds anyway, so the look costs no time per pixel. A place without its own class takes its group's mean (A, B, C, D, E), or no look. `osds.Look.Grade` scales the look (0 is off), and the sky's description in the log names the look in use.

The first fit has one class, Dfa (Chicago, Detroit, Nebraska and the plains): saturation 1.19, contrast 1.09. Am (Miami) and Cfa (New York) had one photo each, so they stay neutral, and so does Laguna Seca (Csb). Each place needs more photographed poses before it gets its own look.

## Matched frames

The before and after frames come from the same chase camera as the launch-video shots:
- Ocean Drive at the Bon Air block, heading 190;
- the Laguna Seca approach to the first left-hand corner, `-OsdsStart=36.5838,-121.75776,180`.

They are in `C:\aiwork\look-lane\match\`, outside the repo, with the camera transform in a `.txt` next to each image.
