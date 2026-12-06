# Pre-baked AI detail: first test at a Laguna Seca corner (2026-12-06)

The Owner's idea: let an AI add the detail offline, as a composite per kind of object, so that the game only draws the result. A real-time filter on this GPU can correct colour and tone, but it cannot invent texture (see [neural-filter.md](neural-filter.md)). The plan has four steps:

1. Render views of one corner, each with its depth and a surface id per pixel.
2. Repaint each view with an open image model, rule by rule ([composite-rules.json](../../data/look/composite-rules.json)), with depth ControlNet holding the geometry.
3. Project the repaints back into albedo and detail textures, with no light baked in, and paint the far hills as a backdrop.
4. Drive it. The game then pays only for textures, so the GPU cost is texture memory, not time.

Step 2 ran once here. Steps 3 and 4 are not built yet.

## What ran

- **View:** chase camera on Laguna Seca, 300 m round the course from the line (`-OsdsTrack=lagunaseca -OsdsTrackAt=300`, a new start option). Ultra, 1920x1080, traffic off. The camera transform is in `C:\aiwork\look-lane\match\repaint-sd15-laguna.txt`.
- **Buffers:** Unreal's own buffer dump, `r.BufferVisualizationDumpFrames 1` and `r.BufferVisualizationDumpFramesAsHDR 1` with `HighResShot 1`. It writes BaseColor, SceneDepthWorldUnits (half float, in metres, with the sky at 65504), WorldNormal, Roughness and more as EXR, at no code cost. The 8-bit SceneDepth dump wraps every few metres and is useless as depth.
- **Model:** Stable Diffusion 1.5 (`stable-diffusion-v1-5/stable-diffusion-v1-5`, fp16, CreativeML OpenRAIL-M) with ControlNet v1.1 depth (`lllyasviel/control_v11f1p_sd15_depth`, fp16, OpenRAIL). That is 2.7 GB on disk, because there is no room for SDXL yet. [repaint_views.py](repaint_views.py) uses diffusers, and an SDXL folder swaps in by path.
- **Cost:** 48 s for the view with two rules at 768 px and 20 steps; 38 s to load the model; 3.75 GB VRAM peak.

## What it showed

Images are in `C:\aiwork\look-lane\baked-ai-detail\repaint1\` (`laguna-t2.side.png`, with the masks in `laguna-t2.masks.png`).

- **The asphalt repaint works.** The track came back darker, with aggregate, patches and tyre marks, and the edge line stayed in place. This is the kind of detail the Higgsfield frame has and ours does not.
- **The masks are the weak part.** Without a real id buffer, `rule_masks()` guesses surfaces from base colour and depth:
  - the green car read as grass, so it was repainted into a wrecked car;
  - the white edge line read as kerb;
  - most of the pale ground matched no rule at all.

  Every rule needs a true surface id per pixel, from custom stencil values per tile layer and per track part. The car and every other moving thing must be excluded.
- **The far ground was never repainted.** The pale, nearly white ground at Laguna is wrong in the game itself: the terrain albedo is too high for November's golden and green grass. A repaint can paint over it, but the terrain material should be fixed first.
- **No seams yet,** because there is only one view. Seams and smearing come with step 3, when 50 to 100 views overlap on one texture.

## Next

1. A surface-id buffer: custom depth and stencil written per tile layer, track part and car, then dumped with the other buffers.
2. 50 to 100 views along the corner. `-OsdsTrackAt` steps round the course and the AB file takes one view per variant.
3. Projection: per texel of each surface, take the best-facing view's repaint, then blend. Store the result as a detail texture per tile layer, not new geometry.
4. SDXL (OpenRAIL++) once there is about 10 GB of free disk.
5. Measure the disk MB of the baked textures and their VRAM in game, then drive the corner with video.

Estimate (not measured): 100 views × 6 rules × about 25 s ≈ 4 h offline per corner on this GPU with SD 1.5, and about 3 times that with SDXL.

## Second test: the whole corner, baked and driven (2026-12-06)

What ran, in order (tools in this folder):

1. `osds.Look.IdView 1` paints each surface by its class (`data/look/id-map.json`). Anything the id view leaves unchanged keeps its own base colour, so cars, trees and other non-tile actors are never repainted.
2. `bake_poses.py lagunaseca --from 250 --to 450 --step 10` gives 63 views, at -4, 0 and +4 m across the track, 1.65 m above the ground and pitched down 18 degrees. `-OsdsRealismPose=<poses> -OsdsRealismDump` captures each view with its buffers, then the id view. While the car is hidden, the world now streams around the pose camera; before that change every pose 300 m from the car timed out.
3. `bake_corner.py` repaints each view with SD 1.5 + ControlNet depth, per rule (asphalt, cured grass, run-off), at 768 px and 16 steps. It projects each ground pixel within 30 m into a 5 cm top-down grid in tile coordinates, weighted 1/depth². The result is `bake.png` (2126 x 3955, 6.5 MB) and `bake.json`.
4. `-OsdsBake=<dir>` or `osds.Look.Bake <dir>` lays the bake over the ground as a translucent deferred decal, 106 x 198 m. The decal places the texture by world position, and only world tiles receive it.

Results:

- **Geometry.** The dumped `SceneDepthWorldUnits` behaves as distance along each pixel's ray, not along the view axis. Read as view depth, a flat road bent down by 0.5 m at the frame's sides and every view's edge lines landed in a different place. Read as ray distance, the road is flat to 5 cm and 63 views give one sharp edge line and one set of kerbs.
- **Repaint.** 63 views took 12 min (about 10 s per rule per view after loading), with 3.75 GB of VRAM at peak. With "aged" in its prompt and strength 0.45, the asphalt rule drew alligator cracking over the whole track. It is now "smooth, well-kept" at 0.3, with cracks in its negative prompt.
- **Seams.** Averaging 63 repaints showed each view's own tone shift as panels along the track. `--detail-only` passes only the repaint's detail (the repaint divided by the frame, then divided by its own blur of about 1 m). With it the panels are gone, and the game keeps the tone.
- **In game.** The decal costs 0.02 ms of GPU time (16.92 against 16.94 ms) and holds a 2126 x 3955 RGBA8 texture, about 34 MB without mips. Placement checks out with `osds.Look.BakeDebug 1`, a UV grid. From the chase camera the gain is small: the asphalt and run-off get finer aggregate and dust, but at 5 cm a texel the detail is about what the game's own grain textures already give. Two bugs came up and are fixed. The first decal material failed to compile (a vector parameter's RGB output has no A) and drew black. A decal also projects onto anything in its box, including the car, so only the ground receives it now.
- **The drive.** Preflight `track-lagunaseca`, Miata, keen driver, traffic off, window shown, with sound: PASS, 754 m. Its p95 frame time is 44.7 ms, the same as the drive without the bake (44.4 ms).
- **Not the bake:** the Miata's cockpit turns light grey in direct sun from about 28 s into this drive, with or without the bake. It is a separate look bug (interior albedo or missing sun shadowing in an open car).

Offline cost of one corner: 4 min capture + 12 min repaint + 3 min projection ≈ 20 min, 2.7 GB of buffer dumps (moved to D:), 6.5 MB per bake.

What would make it worth it: repaint at 1024+ px with SDXL on crops near the camera (the texel is the limit, not the model), keep the repaint's tone where views agree, and bake per tile layer rather than as one decal.
