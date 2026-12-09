# meshy-car: a Meshy model into OSDS as a drivable car

Players make cars on [meshy.ai](https://www.meshy.ai). The Claude Code skill `/meshy-car` (`.claude/skills/meshy-car/SKILL.md`) looks up the real car's data and writes its car file. This tool fits the model to that file and installs both in the game folder.

```
bun install --cwd scripts/meshy-car          # once
bun scripts/meshy-car/meshy-car.mjs --car my_car.json --glb model.glb --game <game folder> [--height-m 1.235] [--paint "#1f4a36"]
bun scripts/meshy-car/meshy-car.mjs --help
bun scripts/meshy-car/test/run.mjs           # offline test, about 30 s
```

## What a Meshy car looks like, and what the tool does about it

A Meshy GLB is one fused mesh with one atlas texture (wheels, glass and lamps are not separate), about 1.2 million triangles, arbitrary size, with light and shine baked into the texture. Its API documents the GLB output, the optional PBR maps (`enable_pbr`) and the v2 task endpoint `GET /openapi/v2/tasks/{id}` ([docs](https://docs.meshy.ai/api/v2/image-to-3d)).

1. **Stand it up.** +Y up, as glTF and Meshy use; a model whose Y is too tall for a car is turned so its shortest axis is up, and turned over if the roof is at the bottom.
2. **Find the wheels.** The lowest points under each corner give the four contact patches; a circle fitted to the lower half of each tyre's outline (below the hub, where the body does not reach) gives the hub and the tyre radius.
3. **Which end is the front.** Red lamps mark the rear, white lamps off the centreline the front (a white number plate on the centreline does not count). On a red car only the head lamps are used; the tool warns when it is unsure (`--flip` turns the car round).
4. **Scale.** Along the car to the car file's wheelbase exactly; across to its mean track (at most 10 %); the wheels about their hubs to its tyre radius (at most 15 %); up to the published height when `--height-m` is given (at most 10 %). Bigger misses are reported, because they mean the model is not this car.
5. **Cut the wheels out.** Every triangle inside a wheel's cylinder (tyre radius x 1.03, from the outer face inward by 1.3 tyre widths) becomes that wheel; thin webs joining a tyre to the body are dropped.
6. **Sort the surfaces into roles** by their texture colour and place: `paint` (the commonest colour on the outside of the doors, and everything near it), `glass_dark` (dark surfaces high up between the axles; skipped when the roof itself is dark, as on a soft top), `lamp_rear`, `lamp_front`, `lamp_amber`, `tyre`, `wheel_alloy`, and `authored` for the rest (it keeps Meshy's texture). Only outside surfaces count: the interior and the insides of panels are found by depth maps from above, the sides, the front and the back. A neighbour vote smooths speckle. Paint becomes the game's clear-coat paint in one colour, which removes Meshy's baked shine there; the tyres become the game's plain rubber.
7. **Reduce** to 150,000 triangles (car contract v1's estimate for a Drivable car with a cabin) with meshoptimizer, which keeps UV seams and role borders; each wheel gets up to 8,000.
8. **Write** `body.gltf` + `body.bin` + textures (the loader on main reads images from files, not from inside a .glb): nodes `body` and `wheel_fl`, `wheel_fr`, `wheel_rl`, `wheel_rr` at the hubs, metres, origin on the ground midway between the axles (car contract v1, section 2). Textures over 2048 px are halved.
9. **Install** into the game folder, which works in a checkout and in an installed game (both read these files from disk; see `scripts/package.ps1`): `data/cars/<id>.json` (with `drivable`, `model_scene` and a collision box fitted to the body, marked as estimates), the car's entry in `Content/Vehicles/CarPresentation.json` (edited as text, every other entry byte for byte the same, a backup kept once as `.before-meshy-car`), and `data/art/player/<id>/` with the model, `preview.png`, `import-report.md`, `import.json` and `provenance.json`. It refuses an id that belongs to a car it did not make.

## Limits

- No cabin: no steering wheel or dials, so the driver's view falls back to the chase view (the camera does this for any model without a steering wheel).
- Doors, bonnet and boot are part of the body.
- The colour sorting assumes one paint colour; two-tone cars keep the second colour as the model's texture.
- `data/art/player/` is git-ignored: imported cars are the player's, not the project's.
- When PR #214 (player car folders in `Saved/PlayerCars/`) merges, the install step should move there.

## Licences

`@gltf-transform/core` and `/extensions` (MIT), `meshoptimizer` (MIT), `fast-png` (MIT), `jpeg-js` (BSD-3-Clause). Models made on Meshy's free plan are CC BY 4.0; on a paid plan the maker owns them ([Meshy help](https://help.meshy.ai/en/articles/10137554-what-is-the-ownership-of-the-generated-models)).
