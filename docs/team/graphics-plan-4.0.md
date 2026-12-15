# OSDS 4.0 graphics plan (draft, 2026-12-14)

**Sources.** Four research reports: render path and light, surfaces and materials, cars and camera, and how top games do it. Two more reports (the art layer and the tile pipeline) are added at the end. Nothing in this plan was run in the game: every cost is an estimate, and no frames were viewed.

**Where the work runs.** Each item says which of these it is:

- (1) Offline, or in the helper, and cached on disk.
- (2) On the CPU when the tile loads.
- (3) On the GPU, once per tile (a bake).
- (4) Every frame.

OSDS builds each tile when it loads and then caches it, so we move cost into (1)–(3) wherever we can.

## Today the graphics work by...

- **Camera and exposure.** The exposure meter works like a phone camera in HDR mode. It keeps every sunlit frame at least 0.5 EV too bright (`OsdsEnvironment.cpp:563-574`). Local exposure flattens the contrast. No film curve is set. The same exposure settings are written in 3 places with different values.
- **Meter and cockpit.** The meter also measures the dark dashboard, so it opens up. This is likely why the dash looks grey and the cabin flickers.
- **Light.** Lumen GI is hardware on High and Ultra. Runtime tiles have no distance fields, which gives the dark spots (#164). Haze and sky are set for sea level and Miami everywhere.
- **Surface colours.** Asphalt, grass and soil already have the right albedo in code (asphalt 0.055–0.125). The pale look comes from exposure, not from the materials.
- **Ground.** The ground is a 2.4 m per pixel aerial photo with tiled close-up scans. Wild grass is drawn in a straw colour with no blades. Steep banks smear the photo. Every place reuses the same scans.
- **Buildings.** Buildings are boxes with one wall colour. The photo does not set roof or wall colours.
- **Paint and signs.** Road paint and signs do not reflect headlights back, so at night they are about 100x too dim. Metal is set to 0.6 metallic, which is a guess.
- **Cars.** Car paint and glass are set up correctly. But there is no contact shadow or AO under the car, so cars look like they float.
  - The mirror is 768×320, although the code comment asks for 1152×480.
  - The cockpit camera widens with speed.
  - One motion blur value is used for every camera.
- **Upscaler.** On main, DLSS is the default on High. This breaks the Owner rule. PR 236 makes TSR the default.

## Our plan is to...

Ranked by realism gained per ms.

1. **Fix the camera chain** (4), 0 ms.
   - One place for the exposure and tone settings.
   - A GT7-style film curve and eye-like exposure. BeamNG made the same change.
   - Mask the windscreen area from the meter, from PR 236.
   - Done when: a grey card reads sRGB 117±10 on 20 poses, and the dash flicker stops.
2. **Audit albedo on screen** (1), 0 ms.
   - Measure each surface against a grey card. Change a number only if the measurement says so.
   - Add an albedo debug view.
   - Done when: asphalt reads 0.05–0.12 and grass 0.08–0.25.
3. **Sharper photos** (1), 0 ms per frame.
   - Pixel-test the PR 236 zoom-16 photo first.
   - Add NAIP at 60 cm or 30 cm, with sun shadows removed and the colour matched offline. Cache it per tile.
   - Done when: more fine detail shows near the car, and colour seams between sources stay under 10 %.
4. **A per-tile look bake** (2) and (3), 0 ms per frame.
   - When a tile loads, bake road wear, tyre paths, patches, oil strips, faded paint, wetness and the road-to-ground blend into its textures, and cache them on disk.
   - FH5 drives its materials from data in the same way.
   - Take roof and wall colours from the de-lit photo.
   - Done when: frames next to real photos match within ±10 % patch luma.
5. **Light per place** (1), 0 ms.
   - Feed each tile's ground albedo into the sky light.
   - Set haze and cloud base from the real ground height.
   - Done when: the shade-to-sun ratio is within 20 % of the photo.
6. **Ground the cars.**
   - Bake one AO texture per car when it loads (2), then draw it as a decal (4) for 0.05 ms.
   - Done when: a dark line shows where each tyre meets the road.
7. **Cockpit camera** (4), 0 ms.
   - No speed widening in the cockpit view.
   - Motion blur 0.08 in the cockpit and 0.15 in chase.
   - Faster exposure adapt in the cockpit.
   - Check each car's eye point so the road shows below the dash.
8. **Grass tufts 0–30 m.** Scatter on the CPU at load (2), then about 0.8 ms per frame (4).
9. **Fix #164 dark spots.**
   - Build distance fields per tile on a worker thread (2), then cache them (1). This adds about 0.3 ms per frame.
   - Done when: fewer than 10 % of cockpit pixels are black.
10. **Smaller fixes, each 0.05–0.4 ms:**
    - Paint and signs reflect headlights back.
    - Triplanar photo on slopes over 30°.
    - Metal set to 1.0 metallic.
    - Mirror at 1152×480 every 2nd frame.
    - Parked-car glass stays clear out to 40 m.

## Cut

- DLSS 5, frame generation, MegaLights, Substrate and neural texture compression: too slow or not supported on the RTX 2070.
- Photogrammetry at road level: it looks melted up close.
- Real-ESRGAN on the photos: it makes up detail.
- Ultra Epic GI: it costs 1.5 ms for no visible change.
- The Cine pass in play, and HDR output for now.

## The photo as an art layer

Today the photo is only a picture on the ground. Our plan is to read it, and let it decide where things go and how strong they are. The shader still draws the fine detail.

| Photo | What it can decide (an object needs about 3 pixels) |
|---|---|
| 60 cm | Ground class, crop blocks, roof colour, tree crowns, pools, average road tone, car density |
| 30 cm | Also driveways, sheds, hedges, crosswalks, large patches |
| 7.6 cm (Connecticut) | Also lane paint, oil strips, wheel paths, patches |
| None | Cracks, mailboxes and wall colours. Rules and the tile seed place these |

- One art map per tile: 512 x 512, four channels (road wear, paint state, stain or patch, confidence), plus a list of object seeds. About 0.2 to 0.6 MB on disk (estimate).
- Low confidence (shadow, wet road, tree cover) falls back to the rules.
- Where there is no detail, the photo sets the amount and the tile seed sets the position, so places differ without random noise.
- Licence: Planetary Computer's NAIP record says "proprietary", while USDA describes NAIP as public domain. Save USDA's own terms in `licenses/` before this ships.

## The tile load: cache first, then paint

Today `FOsdsWorldCache` (ADR 0005) is only a plan. Each visit rebuilds the mesh, mask, recipe and mips. Real-ESRGAN takes 27 to 31 s per photo on the CPU (old logs).

At 35 m/s a tile has about 8.6 s of lead and the fetch and build use about 10 s of it in places like Detroit (median build 14.4 s). So dense cities already miss the budget. The order is:

1. Measure each stage (fetch, build, bake, upload, video memory).
2. Cache the mask and recipe on disk, one `.look` file per tile, with a version per layer.
3. Compress the mask, recipe and photo (BC1, BC5, BC7). Target: 70 % less video memory.
4. Only then add the art map. Fade it in over 1.5 s, beyond 150 m or off screen.

Limit for the bake (estimate): 1 s of one low-priority CPU core per tile. Start on the CPU, because the GPU has no spare time at 28 W.
