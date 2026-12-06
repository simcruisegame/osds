# Car model search, first pass (2026-12-05)

Searches: `bun authoring/cars/sketchfab.mjs search "<q>" --license=by,cc0 --max-faces=250000 --count=24`; the raw lists are the `search-*.txt` files here. Sketchfab's licence field is what the uploader typed, so a CC BY tag is not proof by itself.

Rules for a candidate: CC BY 4.0 or CC0 (no NC, ND or SA), a road car (no race, widebody or rally kits), under 250k faces, and an uploader who made it. Many hits are files taken from other games (titles name Need for Speed, Asphalt 8, Initial D, Forza export names such as `2015_nissan_gt-r_r35`); a game's model is not the uploader's to licence, whatever the tag says, so those are refused.

Every model names its maker in the title, so `fetch` needs `--allow-brand`; the game shows a made-up or plain name and no badges (docs/cars.md), and badges and lettering come off before a commit.

| Car | CC0 hits | CC BY hits | Refused at once | Still to check on the model page (author made it, licence, badges) | Risk |
|---|---|---|---|---|---|
| GR86 | 0 | 4 | wheels only, a generic "Toyota" | `b934f7f0` "Toyota GT86 1st Gen" (7k faces, the older 86, low detail) | high: no current GR86 |
| Mustang GT S550 | 0 | 4 | RTR spec 3 (kit) | `0382a22e` 2015 GT (85k), `f40d985f` 2015 GT (57k), `123bf7e1` 2018 GT (215k): uploaders that also post game-style sets, check the source | medium |
| M3 E46 | 0 | 24 | GTR race cars, NFSMW, Minecraft, Pandem kit, bumper, E92 | `325f74ef` (157k), `74916396` red (71k), `04b41159` (25k), `614c2f16` MSport (51k), `f5f00aec` (68k) | medium |
| Supra A80 | 0 | 11 | Initial D and D1GP cars, engine only, cartoon | `8bebdee2` mk4 (227k), `3c6d2551` MK4 (249k), `841a4ba0` (28k) | highest, as expected |
| WRX STI | 0 | 24 | rally, Asphalt 8, NFS set, custom, ARX | `b28de80b` 2019 Final Edition (25k), `b61292f5` 2010 (50k), `d2a7a11f` 2006 (19k), `ee2b9482` WRX VB (63k) | medium |
| GT-R R35 | 0 | 24 | Nismo GT3, kits, Initial D, D1GP, bumper, concept | `305360bc` (102k), `5d0613a8` 2023 Nismo (186k), `2cfa2833` 2017 Premium (70k), `4a68b68f` draft (26k) | medium |

Next: open each "still to check" page, keep a screenshot of the licence box and the author's other uploads as proof here, and fetch the best one per car with a token (fetch needs `SKETCHFAB_API_TOKEN`, which this PC does not have yet).

## Second pass: model pages and uploaders (2026-12-05, Sketchfab API `v3/models/<uid>` and a search by uploader)

| Car | Model | Uploader | Faces | Verdict | Why |
|---|---|---|---|---|---|
| Supra A80 | `3c6d2551` Toyota Supra MK4 | samydepapelo3 | 248,771 | likely original (weak) | own real-car catalogue, no game names; best lead for the A80 |
| Supra A80 | `841a4ba0` Toyota Supra | delovoy_ilyxa | 27,524 | likely original, stylised low poly | own style and portfolio; too simple for the player car |
| Supra A80 | `8bebdee2` Toyota Supra mk4 | BlackSnow02 | 226,718 | unclear | no source given; another upload says its base was "taken from the files" |
| M3 E46 | `74916396` E46 M3 Red | BaseOptimal | 70,612 | likely original, derived | a colour variant that credits other community models; trace the base model's licence too |
| M3 E46 | `325f74ef` M3 E46 | vasilebetivu62 | 157,195 | refused: likely game rip | GTA San Andreas tags; the uploader's other car says "exported from gta san andreas" |
| Mustang S550 | `0382a22e` 2015 GT | Car2022 | 85,435 | unclear, leaning original | spec-only text, Unity tags, credited as a modeller elsewhere |
| Mustang S550 | `f40d985f` 2015 GT | tangwang920 | 56,928 | unclear | uploads game characters too; no source |
| WRX STI | `b28de80b` 2019 Final Edition | adrianaflak09 | 25,323 | refused: likely game rip | 7 of the uploader's 12 models say "Model from" Need for Speed or Real Racing 3 |
| GT-R R35 | `305360bc` GT-R R35 | azzylino | 101,720 | likely original (weak) | Blender work, own body kits |
| GT-R R35 | `2cfa2833` 2017 Premium | adrianaflak09 | 70,126 | refused: game rip | its description says it is from Need for Speed Heat |

"Likely original" is not proof. Before a fetch, ask the uploader to confirm they made it (Sketchfab message), and keep that answer and a capture of the licence box here. Still no lead for a current GR86 or the WRX STI.
