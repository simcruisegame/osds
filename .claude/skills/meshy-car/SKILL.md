---
name: meshy-car
description: Bring a car the player made on meshy.ai into OSDS as a car they can drive. Use when someone has a Meshy model (.glb file or Meshy task id) of a real car and wants to drive it in the game, or says "import my Meshy car".
---

# Meshy car into OSDS

The player gives you a Meshy model of a real car and the car's name. You look up the real car's data, write its car file, run the importer, check the picture, and tell the player how to drive it. The importer (`scripts/meshy-car/`) does the mesh work: it stands the model up, finds the four wheels, scales the body to the real wheelbase and track, cuts the wheels out so they spin, cuts the mesh to about 150,000 triangles, sorts the surfaces into paint, glass, tyres and lamps, and installs the car.

## 1. Ask for what you need (one message)

- The model: a `.glb` exported from meshy.ai (Download, GLB), or a Meshy task id plus their API key in the `MESHY_API_KEY` environment variable. Never ask them to paste the key into the chat.
- The car: year, make, model and trim, for example "2001 Mazda MX-5 Miata LS". Ask for the paint colour name too, if they know it.
- Their Meshy plan, for the credit: a free-plan model is CC BY 4.0 and the credit must name Meshy. On a paid plan they own the model ([Meshy help](https://help.meshy.ai/en/articles/10137554-what-is-the-ownership-of-the-generated-models)).

## 2. Find the game folder

It is the folder with `data/cars/` and `Content/Vehicles/CarPresentation.json`. In a checkout it is the repository root. In an installed game it is the `OSDS` folder inside the install folder. The installer's default is `%LOCALAPPDATA%\Programs\OSDS\OSDS` (or `C:\Program Files\OSDS\OSDS` for an install for all users).

## 3. Look up the real car (web search, every number sourced)

Search the web. Do not use numbers from memory. Prefer the maker's specification sheet, then instrumented magazine tests (Car and Driver, Motor Trend, Road & Track), then trusted spec databases. Follow `docs/cars.md` ("The method") and `.claude/rules/car-data.md`: every number names its source in `sources`, or is marked "(estimate)". Collect:

- Size: wheelbase, front and rear track, length, width, height, kerb mass, weight split front/rear.
- Tyres: the stock size (for example 195/50R15 gives `tire_width_m` 0.195, `tire_aspect_ratio` 0.5, `rim_in` 15).
- Engine: peak power and torque with their rpm, redline, layout (`fwd`, `rwd`, `awd`), aspiration, transmission type, gear ratios and final drive.
- Steering ratio (overall), and ABS, traction control and stability control (fitted or not).
- One instrumented test, if there is one: 0-60 mph, 70-0 mph (or 60-0) and skidpad g.
- Paint: the factory colour name and a hex colour from a photo or paint chart (an estimate unless a paint maker publishes it).

## 4. Write the car file

1. Copy the closest car in `data/cars/` (same layout, body and size) to a new file. Name it in lower case with no spaces, for example `miata_meshy`. The `id` must be letters, digits, `_` or `-`, and must not be an id already in the game.
2. Change `id`, `name` (the model, for example "2001 Miata"), `make` and `body`. Put in every number you found, each with its source. Keep the template's estimates (springs, dampers, inertia, centre of gravity), scaled to the new mass and size, and say so in `sources.estimates`.
3. Set `mount_height_m` = tyre radius + `static_length_m`. The tyre radius is `rim_in` × 0.0127 + `tire_width_m` × `tire_aspect_ratio`. Without this the car floats or sinks.
4. Add `length_m`, `width_m` and `height_m`. The game does not read them, but the import report checks the model's proportions against them.
5. Set the bench targets (`target_0_60_s`, `target_70_0_ft`, `target_skidpad_g`) from the test you found. If there is none, write the reason in `calibration_open`.
6. Write the file into the game folder's `data/cars/<id>.json`, or anywhere: the importer copies it there.

## 5. Run the importer

It needs [Bun](https://bun.sh) and runs from the repository. The first time only:

```
bun install --cwd scripts/meshy-car
```

Then:

```
bun scripts/meshy-car/meshy-car.mjs --car <car.json> --glb <model.glb> --game <game folder> --height-m <published height> --steering-ratio <ratio> --steering-ratio-source "<source>" --paint "#rrggbb" --paint-name "<name>" --paint-source "<source>" --credit "<model name> by <player>, made with Meshy (meshy.ai), CC BY 4.0"
```

Use `--meshy-task <id>` in place of `--glb` to download the model from Meshy. `--help` lists every option. Leave `--paint` out to use the colour measured from the model. That colour is lighter or darker than the real paint, because Meshy bakes light into its texture. Read the printed lines: every `WARNING` matters, and every `ERROR` stops the import.

## 6. Look at the check picture before saying it works

Open `data/art/player/<id>/preview.png` and look at it yourself. Top left: the left side as textured. Top right: the left side by role (paint in the paint colour, blue glass, red rear lamps, pale yellow head lamps, orange indicators, purple tyres, silver rims, grey for the model's own texture). Bottom left: from above, front to the right, with the hubs as green dots. Bottom right: the nose. Grid lines are 1 m apart and the black line is the ground.

- If the car faces backwards (the nose is on the left in the side views, or the bottom-right panel shows the tail), rerun with `--flip`.
- The wheels should sit on the green dots, round and whole. A tyre cut in half, or body pieces inside a wheel, means the wheel search failed. Report it and stop.
- If the paint is wrong, rerun with `--paint`. If paint covers the windows or the lights, or the lamps are on the wrong surfaces, say so. `--keep-paint-texture` keeps Meshy's own body texture instead.
- Brand logos or badges painted on the texture (grille, boot, wheel centres) must not be shared or committed (the project's rule). Tell the player if you see one.
- Read `import-report.md`. If the length, width or height is more than about 5 % off the published size, the Meshy model's proportions are off. Tell the player. The wheelbase is always exact, because the importer scales the model to it.

## 7. Tell the player how to drive it

Restart the game. Pick the car with **Car** in the road atlas (Tab), or start it with `-OsdsCar=<id>`. The model has no steering wheel or dials, so the driver's view shows the chase view. In a repository checkout on the Windows PC you can also run the bench, `powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Filter OSDS.Vehicle.CarTrack.<id>`. You can do an in-game check too, with `scripts/preflight.ps1 -ShowWindow`, while the Owner watches.

Imported cars stay on the player's computer: `data/art/player/` is not committed. Do not commit their car file or presentation entry either, unless the Owner decides to ship the car (ADR 0007: only cars that pass every Bench are offered).

## What it cannot do yet

- No cabin: Meshy's interior is one shell, so there is no steering wheel or dials to animate.
- Doors, bonnet and boot do not open, and nothing is split off the body except the wheels.
- Front and rear are told apart by the lamp colours. On a red car only the head lamps are used, and the importer warns when it is unsure.
- The game's `Saved/PlayerCars/<id>/` folders (PR #214) are not used yet. When that PR merges, the install step should write there.
