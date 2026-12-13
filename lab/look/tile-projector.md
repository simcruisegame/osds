# Tile projector: AI repaint cost and the ground recipe (2026-12-06)

## Live AI repaint on the RTX 2070: no

SD1.5 + depth ControlNet (OpenRAIL), fp16, DPM++ (`C:\aiwork\look-lane\tile-projector\bench_repaint.py`):

| Crop | Steps | Time per crop |
|---|---|---|
| 768 px | 16 | 3.46 s |
| 768 px | 8 | 2.08 s |
| 512 px | 8 | 0.78 s |
| 1024 px | 8 | 28.2 s (out of video memory) |

Model load 6.5 s, peak video memory 7.63 GB of 8 GB. A zoom-16 tile (about 550 m at Miami) at
25 cm per texel is about 9 crops of 768 px: 3 to 5 minutes with the whole GPU, against 12 s per tile at
100 mph. An AI repaint can only be an offline bake or a cache, never beside the game.

## The ground recipe (OsdsGroundRecipe)

What the research page asked for (one recipe per cell, expanded on the GPU from library materials).
Built on the tile worker from what the tile already placed (land-cover mask, paths, roads, building
footprints, palms): one RGBA texel per 0.54 m (1024 x 1024 per tile, sRGB like the mask, with mips).

- R wear: grass trodden thin within about 2 m of a path, and in noise patches (desire lines).
- G grime: wall bases (1.2 m) and road edges (0.8 m), patchy.
- B litter: a ring about 2.6 m round each palm.
- A edge: within 1.5 m of a cover boundary (where grass frays).

The ground shader (GroundCode) reads it when `RecipeOn` is 1 and breaks each channel up with noise below
the texel. `-OsdsNoGroundRecipe` leaves it out. Test: OSDS.World.GroundRecipeDistance.

Measured at the Ocean Drive park (`C:\aiwork\look-lane\run-park.ps1`, poses park-east, park-south,
park-aerial, ocean-street):

- Build: 287-394 ms per tile single-threaded; 91-135 ms with ParallelFor (worker, no frame cost).
- Video memory: about 5.3 MB per tile with mips (50-130 MB for the loaded ring).
- GPU: one more texture fetch and a few noise lookups in the ground shader (not measurable in the A/B noise).
- Look: from above, worn fringes along paths, litter under palms and worn patches read clearly. From a
  car or a person's eye the change is small: the ground's big gap to the targets is shading and 3D clutter
  (tufts, fronds, sand), not colour.

Next: the overlay library (Test 5: AI-made RGBA decals with normal and roughness placed by this recipe),
and the sharp strip texture (Test 4) on a 200 m strip of Ocean Drive, compared on the same poses.
