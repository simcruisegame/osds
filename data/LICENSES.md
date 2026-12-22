# Licences of the bundled data

The game code is [MIT](../LICENSE). The data in this folder is not all MIT. This page lists every folder, its licence and the credit it needs. Every maker, with links: [CREDITS.md](../CREDITS.md).

## Made from OpenStreetMap: ODbL 1.0

These folders hold data made from OpenStreetMap. We offer them under the [Open Database License (ODbL) 1.0](https://opendatacommons.org/licenses/odbl/1-0/). If you use or share them, say "© OpenStreetMap contributors" and share a changed database under the same licence. More: <https://www.openstreetmap.org/copyright>.

| Folder | What it holds | Credit |
|---|---|---|
| `data/tiles/` | The bundled start area: roads, buildings, ground height, trees | © OpenStreetMap contributors. Tiles: OpenFreeMap © OpenMapTiles. Heights: USGS. Trees: WRI and Meta canopy heights, source imagery © 2016 Vantor, CC BY 4.0, changed |
| `data/map/` | The map drawings of the start area | © OpenStreetMap contributors. Tiles: OpenFreeMap © OpenMapTiles |
| `data/observed/` | One observed street | © OpenStreetMap contributors |
| `data/tracks/` | Race track courses and track cards | © OpenStreetMap contributors. Heights in `surfaces.json`: USGS, public domain |
| `data/start/` | Start places and their roads | © OpenStreetMap contributors |
| `data/knowledge/places/` | Building facts of the start area | © OpenStreetMap contributors; Wikidata (CC0) |
| `data/knowledge/furniture/` | Benches, hydrants and other street objects of the start area | © OpenStreetMap contributors |
| `lab/fixtures/` (outside this folder; all but `guard-rails-synthetic-overpass.json`, which we wrote) | Small map cut-outs for the tests | © OpenStreetMap contributors, via OpenFreeMap |

The aerial photographs in `data/tiles/aerial/` are not OpenStreetMap data and not under the ODbL: see the next table.

## Other data that is not MIT

| Folder or file | Licence | Credit |
|---|---|---|
| `data/knowledge/areas/` | Facts read from Wikipedia, whose text is [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) | Wikipedia authors; each file names its pages |
| `data/climate/` | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | Köppen-Geiger climate classes 1991-2020, Beck et al. 2023; changed: cut down to a coarser grid |
| `data/tiles/aerial/` | US public domain | Aerial photographs: USDA / USGS The National Map; changed by OSDS |
| `data/ai/real-esrgan-general-x4v3.onnx` | BSD 3-Clause | Xintao Wang and others; [licence](../licenses/Real-ESRGAN-BSD-3-Clause.txt) |
| `data/ai/scan-eye-student.onnx` | Our layers MIT; the first two Satlas stages [ODC-BY 1.0](https://opendatacommons.org/licenses/by/1-0/) | Allen Institute for AI; trained with labels © OpenStreetMap contributors and others, see [CREDITS.md](../CREDITS.md#ai-models) |
| `data/fonts/overpass/` | SIL OFL 1.1 | Delve Withrington and the Overpass Project Authors; [licence](fonts/overpass/OFL.txt) |
| `data/art/traffic/` | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), changed by OSDS | One maker for each model: [Traffic models.txt](../licenses/Traffic%20models.txt) and the `license.txt` beside it |
| `data/art/ground/`, `data/art/plants/`, `data/art/props/` (all but `mailbox.glb`, ours) | CC0 | Poly Haven |
| `data/art/cc0/` (in a packaged game; not in git, fetched by `scripts/fetch-cc0.ps1`) | CC0 | Photo scans by Poly Haven and ambientCG |
| `data/art/trees/` | CC0 for the street oak and the bark; the rest is ours, MIT | Innerscene; Poly Haven |
| `data/art/rooms/`, `data/art/surfaces/`, `data/art/detail-kit/` | Made with Stable Diffusion XL (CreativeML Open RAIL++-M; its makers claim no rights in the output) and CC0 scans | [AI-painted rooms.txt](../licenses/AI-painted%20rooms.txt), [AI-painted wear.txt](../licenses/AI-painted%20wear.txt), [CREDITS.md](../CREDITS.md) |
| `data/sound/reference/` | Numbers measured from recordings, CC BY 4.0 or CC0; no audio | Each file names its recording: [Engine sound recordings.txt](../licenses/Engine%20sound%20recordings.txt) |
| `data/telemetry/` | MIT, © 2023 comma.ai | [README](telemetry/comma-odyssey2018/README.md) |

## Ours: MIT

`data/art/ui/`, `data/assets/`, `data/brand/`, `data/carla/` (lists about CARLA's art, not the art), `data/cars/`, `data/look/`, `data/physics/`, `data/racing/`, `data/sound/voices/`, `data/tuning/`, `data/test-places.json` and the other files of `data/knowledge/`. Published figures in them name their source.

## Outside this folder

- `Plugins/FSR/`: MIT, © Advanced Micro Devices, Inc.
- `licenses/`: the licence texts of the libraries we use.
- `lab/`: research. Some pictures there are adapted from photographs under CC BY-SA; each folder's README or receipt names the maker and the licence. They keep that licence. The map cut-outs in `lab/fixtures/` are under the ODbL (first table).
- CARLA's art (CC BY 4.0) is fetched when the game is built and is not in this repository: [CARLA.txt](../licenses/CARLA.txt).
- Unreal Engine belongs to Epic Games and is not in this repository. It has its own licence.
