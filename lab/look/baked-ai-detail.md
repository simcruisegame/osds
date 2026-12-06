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
