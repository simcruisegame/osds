# Illusion pass and GPU time back (2026-12-06)

Branch `look/illusion-pass` (local). Ocean Drive start (25.7824, -80.1301, heading 190), chase camera,
Ultra preset, 1920x1080, RTX 2070, UTC 2026-12-06T15:20:31Z (the time of the owner's Ocean Drive target).
Dynamic resolution off in every variant (`r.DynamicRes.OperationMode 0`). Tool: `-OsdsDriveAB`, 10 s per variant.

## GPU time

| Variant | Commands | GPU ms (avg) | fps |
|---|---|---|---|
| native | 100 % TSR | 23.49 | 37.3 |
| native (again, end of run) | | 23.65 | 39.5 |
| tsr67 | `r.ScreenPercentage 67; r.Tonemapper.Sharpen 0.8` | 16.25 | 56.6 (vsync cap) |
| lite | `sg.GlobalIlluminationQuality 1` (Lumen Lite: irradiance volume) | 18.60 | 49.9 |
| tsr67 + lite | both | 12.61 | 57.6 (vsync cap) |
| cine | `osds.Look.Cine 1` | 24.61 | 37.9 |
| cine, no depth of field | `osds.Look.Cine.DofFstop 32` | 23.97 | 39.0 |
| cine, no sun rays | `osds.Look.Cine.Rays 0` | 24.49 | 37.7 |

TSR 67 % with Lumen Lite takes 46 % of the GPU time away; side by side the frames are hard to tell apart
(the sharpen keeps the 67 % frame crisp). The cinematic pass costs about 1.0 ms: depth of field about
0.6 ms, sun rays about 0.1 ms, the rest (grade, grain, bloom, haze) about 0.3 ms.

## The cinematic pass (`osds.Look.Cine`, AOsdsEnvironment::ApplyCameraLook)

Off by default. Grain, depth of field (not in the driver's view), a warm split tone scaled by daylight,
sun light-shaft bloom, aerial-perspective haze, bloom and vignette; each has its own cvar
(`osds.Look.Cine.*`). Judged against the owner's Ocean Drive target: warmer and softer, but the change is
small. The far park is too hazy at Haze 1.6 (try 1.25). The gap to the target is content: palm crowns,
worn park ground, facades, people.
