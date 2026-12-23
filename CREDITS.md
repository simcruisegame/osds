# Credits

OSDS is built on the work of many people and organisations. This file gives credit to each maker whose AI model, data, 3D model, texture, font, library or tool we use, with its licence and a link. We use a work only when its licence lets a free, open-source game use it, and we obey the terms of each licence.

The game code is under the [MIT License](LICENSE). Everything below keeps its own licence. The full licence texts are in [`licenses/`](licenses/). Place-by-place sources (single buildings, surveys, photographs used for one place) are in [Credits.txt](Credits.txt) and [`licenses/Road Atlas.txt`](licenses/Road%20Atlas.txt). How each data layer reaches the game is in [docs/data-sources.md](docs/data-sources.md).

Licences were checked at each maker's own page on 14 November 2026.

## Contents

- [Credit shown in the game](#credit-shown-in-the-game)
- [AI models](#ai-models)
- [Map, elevation and aerial data](#map-elevation-and-aerial-data)
- [Live data while you drive](#live-data-while-you-drive)
- [Cars](#cars)
- [Textures, sky and trees](#textures-sky-and-trees)
- [Fonts](#fonts)
- [Engine, libraries and tools](#engine-libraries-and-tools)
- [Engine sound recordings](#engine-sound-recordings)
- [Nature sound recordings](#nature-sound-recordings)
- [The intro film](#the-intro-film)
- [Logo and brand](#logo-and-brand)
- [Named in our research, not used now](#named-in-our-research-not-used-now)

## Credit shown in the game

Some licences need the credit where the player sees the data, not only in a file. The game shows:

- **On the map and in the route planner:** "© OpenStreetMap contributors" in the corner of each map (`OsdsAtlasUI.cpp`, `OsdsRoutePlanner.cpp`).
- **On the road atlas page:** one line that names OpenStreetMap (ODbL), OpenFreeMap and OpenMapTiles, Photon, USGS 3DEP and Mapzen, USGS NAIP and The National Map, the WRI and Meta canopy height map (CC BY 4.0), Overture Maps, and "full list in DATA-SOURCES.md".
- **On the Credits and legal page** (start screen and Settings, `OsdsLegal.cpp`): the car model makers, CARLA, OpenStreetMap, Overture Maps and its sources, Open-Meteo, AMD FSR, the fonts and Unreal Engine, with the not-affiliated, safety and privacy notes. The makers of the ground photographs too, straight from `data/imagery/sources.json`.
- **In the install folder:** `LICENSE.txt`, `TERMS.txt`, `PRIVACY.md`, `DATA-SOURCES.md`, `CREDITS.txt` (each car model's credit) and `licenses/` (`scripts/package.ps1`).

| Licence | What it needs in the game | Sources under it |
|---|---|---|
| ODbL 1.0 | "© OpenStreetMap contributors" where the map data is seen, and a way to find the licence | OpenStreetMap (roads, buildings, routes, place facts), Overture Maps, Photon search results, adsb.lol aircraft (not used in 2.0.3) |
| CC BY 4.0 | The maker's name, the licence and a link, in a manner that fits the medium | WRI and Meta canopy heights, Köppen-Geiger climate maps (Beck et al.), Open-Meteo weather, Esri Community Maps buildings (through Overture), the Sketchfab cars, ESA WorldCover (training only) |
| ODC-BY 1.0 | Credit to the database maker when you use or share it | Satlas model weights (the first two stages are inside the shipped aerial eye) |
| CC BY-SA | Credit and the same licence for adapted works | The place photographs listed in [Credits.txt](Credits.txt), the Detectron2 weights (development tool) |
| US public domain | Nothing required; USGS, USDA and NOAA ask for credit as a courtesy | USGS, USDA, NOAA, NASA, FHWA, US Army Corps of Engineers data |

**Live data credit on the screen:** the road atlas page shows "Weather by Open-Meteo (CC BY 4.0)". The adsb.lol credit shows only when the aircraft are on (`sc.Feature.Planes`); in 2.0.3 they are off and no aircraft data is fetched.

## AI models

All models run on the player's own computer, or only on our computers when we make the game. No model sends data to a server. The training data of each model is the makers' responsibility; we record what each maker says about it.

| Model | Maker | Licence | What we use it for | Where it is | Training data (as the maker states it) |
|---|---|---|---|---|---|
| [Real-ESRGAN General x4v3](https://github.com/xinntao/Real-ESRGAN) | Xintao Wang, Liangbin Xie, Chao Dong and Ying Shan (Tencent ARC Lab); ONNX export by [Qualcomm AI Hub](https://github.com/qualcomm/ai-hub-models) | [BSD 3-Clause](https://github.com/xinntao/Real-ESRGAN/blob/master/LICENSE) (code and released weights; Qualcomm's card also lists bsd-3-clause) | Adds detail to the aerial photographs the ground is shaded with, once per place, then from a cache | `data/ai/real-esrgan-general-x4v3.onnx` (5 MB), in the installer from 2.0.3 | DIV2K ("academic research purpose only"), Flickr2K and OST, with synthetic damage ([paper](https://arxiv.org/abs/2107.10833)) |
| [Stable Diffusion XL base 1.0](https://huggingface.co/stabilityai/stable-diffusion-xl-base-1.0) | Stability AI | [CreativeML Open RAIL++-M](https://huggingface.co/stabilityai/stable-diffusion-xl-base-1.0/blob/main/LICENSE.md) (use limits in its Attachment A; Stability AI claims no rights in the output) | Made the 8 textures of the fine-detail kit offline (asphalt, concrete, soil, sand, leaf litter; stucco, brick and bark are not used); prompts and seeds in `lab/detail-kit/raw/prompts.json` | Only the textures, in `data/art/detail-kit/`; the model is not in the repository or the game | The model card does not name the training data |
| [Detectron2 Panoptic FPN R50](https://github.com/facebookresearch/detectron2) (semantic head) | Meta AI Research (FAIR); ONNX export by [Qualcomm AI Hub](https://github.com/qualcomm/ai-hub-models) | Code: [Apache 2.0](https://github.com/facebookresearch/detectron2/blob/main/LICENSE). Weights: [CC BY-SA 3.0](https://github.com/facebookresearch/detectron2/blob/main/MODEL_ZOO.md#license) ("All models available for download through this document") | A development tool that finds the walls in place photographs, so that we can measure wall colours | Downloaded into `Saved/AI` by `scripts/ai/fetch_open_models.py`; not in the repository or the game. Only the measured colours are bundled | COCO panoptic (annotations CC BY 4.0; images from Flickr under their own licences) |
| [SatlasPretrain Aerial_SwinB_SI](https://github.com/allenai/satlaspretrain_models) | Allen Institute for AI (Ai2) | Weights: [ODC-BY 1.0](https://github.com/allenai/satlas/blob/main/DataLicense). Code: Apache 2.0 | The whole backbone with our head is the development "satlas_landcover" eye (the teacher); its first two stages (2.1 M of 89.6 M weights) are inside the shipped "aerial_student" eye | The first two stages inside `data/ai/scan-eye-student.onnx`; the whole model only on our computers |
| OSDS aerial student (`aerial_student` scan eye) | OSDS contributors (named OSDS contributors until November 2026) | [MIT](LICENSE) for our layers; it contains the first two Satlas stages above (ODC-BY 1.0: credit to Ai2). Contains information from OpenStreetMap, © OpenStreetMap contributors, ODbL (labels) | Reads the aerial photo of each world tile into land-cover probabilities (road, roof, water, tree, grass, crop, bare, built ground ...) and the place's own colours, on the CPU, on by default (`-OsdsScanEye=none` turns it off); lower 48 states only; in 2.0.3 its classes reach the picture only with the development option `-OsdsScan` | `data/ai/scan-eye-student.onnx` (11 MB), in the installer from 2.0.3 | Trained by us from USGS The National Map aerial photos (public domain) with labels from OpenStreetMap (ODbL), the WRI and Meta canopy height map v2 (CC BY 4.0) and ESA WorldCover 2021 (CC BY 4.0), and the teacher eye's answers on 2,100 more USGS tiles (`lab/scan/`, `docs/research/local-ai-cpu.md`) | SatlasPretrain: USDA NAIP aerial images (public domain), Sentinel-2, Sentinel-1 and Landsat images, labels from OpenStreetMap (ODbL) and new Ai2 labels (ODC-BY) ([dataset notes](https://github.com/allenai/satlas/blob/main/SatlasPretrain.md)) |
| [DeepForest tree crown model](https://github.com/weecology/DeepForest) | Weecology lab, University of Florida (Ben Weinstein and others) | [MIT](https://github.com/weecology/DeepForest/blob/main/LICENSE) (code and the [weights on Hugging Face](https://huggingface.co/weecology/deepforest-tree)) | **Planned, not in the game yet.** Finds single tree crowns in aerial photographs | Not used yet | Millions of tree labels made from lidar by an unsupervised method, then hand labels on RGB airborne images from selected sites ([paper](https://besjournals.onlinelibrary.wiley.com/doi/full/10.1111/2041-210X.13472)) |

The models run with [ONNX Runtime](https://github.com/microsoft/onnxruntime) (Microsoft, [MIT](https://github.com/microsoft/onnxruntime/blob/main/LICENSE)) through Unreal Engine's Neural Network Engine plugin `NNERuntimeORT`. Training and export on our computers use [PyTorch](https://github.com/pytorch/pytorch) (BSD-style), [ONNX](https://github.com/onnx/onnx) (Apache 2.0), [NumPy](https://github.com/numpy/numpy) (BSD 3-Clause) and [rasterio](https://github.com/rasterio/rasterio) (BSD 3-Clause).

An earlier scene model, DDRNet23-Slim trained on Cityscapes, was removed because the Cityscapes data is for non-commercial use only. Its MIT code licence stays in `licenses/DDRNet-MIT.txt` for the record.

## Map, elevation and aerial data

| Data | Maker | Licence | Credit line |
|---|---|---|---|
| Roads, buildings, land use, water, place names, GPS routes, street furniture, guard rails, building facts | [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors | [ODbL 1.0](https://opendatacommons.org/licenses/odbl/1-0/) | © OpenStreetMap contributors |
| Race track courses and track cards (`data/tracks/`) | [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors | [ODbL 1.0](https://opendatacommons.org/licenses/odbl/1-0/) | © OpenStreetMap contributors |
| Vector tiles of the OpenStreetMap data | [OpenFreeMap](https://openfreemap.org/) with the [OpenMapTiles](https://openmaptiles.org/) schema (MapTiler and contributors) | Data ODbL 1.0; OpenMapTiles code BSD 3-Clause | OpenFreeMap © OpenMapTiles Data from OpenStreetMap |
| Lane counts and speed limits | OpenStreetMap contributors, through Esri's OSM North America replica | ODbL 1.0 | © OpenStreetMap contributors |
| Place search | [Photon](https://photon.komoot.io/) by komoot | Software Apache 2.0; results are OpenStreetMap data, ODbL 1.0 | © OpenStreetMap contributors |
| Building heights, roofs, extra footprints, parking lots | [Overture Maps Foundation](https://docs.overturemaps.org/attribution/) | Buildings and base themes: ODbL 1.0 | © OpenStreetMap contributors, Overture Maps Foundation |
| Building footprints inside Overture | [Microsoft Global ML Building Footprints](https://github.com/microsoft/GlobalMLBuildingFootprints) | ODbL 1.0 in Overture (Microsoft's own release is CDLA Permissive 2.0) | Microsoft |
| Building footprints inside Overture | Esri Community Maps contributors | CC BY 4.0 | Esri Community Maps contributors |
| Buildings inside Overture | Google Open Buildings; U.S. Geological Survey | As [Overture's attribution page](https://docs.overturemaps.org/attribution/) lists them | Google Open Buildings; USGS |
| Building use, construction type, foundation height and storeys | [US Army Corps of Engineers, National Structure Inventory](https://www.hec.usace.army.mil/confluence/nsi/) (public base layer) | US public domain | U.S. Army Corps of Engineers National Structure Inventory (USACE NSI) |
| Ground elevation | [USGS 3D Elevation Program](https://www.usgs.gov/3d-elevation-program) (1/3 arc-second and 1 m), Mapzen/Tilezen Terrarium tiles | US public domain; Tilezen [attribution](https://github.com/tilezen/joerd/blob/master/docs/attribution.md) | U.S. Geological Survey; Mapzen |
| Lidar for roofs and road camber | USGS 3DEP lidar (EPT on AWS); Miami-Dade County; NOAA Digital Coast | US public domain; CC0 (Miami-Dade) | U.S. Geological Survey |
| Aerial photographs | [USDA NAIP](https://naip-usdaonline.hub.arcgis.com/) and USGS The National Map imagery; USDA Forest Service (Alaska) | US public domain | USDA Farm Production and Conservation; U.S. Geological Survey |
| Ground photographs of states, counties and cities (from 4.3) | Public orthophotographs, Indiana first: [the full table](data/LICENSES.md#ground-photographs-of-states-counties-and-cities) | CC0, CC BY 4.0, CC BY 3.0 or the maker's own open terms, each with its link in the table | Each maker, in the table and on the game's Credits and legal page; changed by OSDS |
| Tree canopy heights | [WRI and Meta, High Resolution Canopy Height Maps v2](https://registry.opendata.aws/dataforgood-fb-forestsv2/) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | Version 2 High Resolution Canopy Height Maps by WRI and Meta, accessed November 7, 2026, from https://registry.opendata.aws/dataforgood-fb-forestsv2. Meta and World Resources Institute (WRI) - 2026. Version 2 High Resolution Canopy Height Maps (CHMv2). Source imagery for CHM © 2016 Vantor. CC BY 4.0. Tree positions, crown sizes and crown shapes are derived from it (changed). |
| Climate classes (bundled grid `data/climate`, 0.05 degree, cut down from the 1 km map) | Beck, H.E. et al. (2023), High-resolution (1 km) Köppen-Geiger maps for 1901-2099 based on constrained CMIP6 projections, *Scientific Data* 10, 724 | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | Köppen-Geiger climate classes 1991-2020, Beck et al. 2023 (changed: cut down to a coarser grid) |
| Forest type and shrub cover | USGS/USDA LANDFIRE EVT; MRLC NLCD and RCMAP; USDA ARS Rangeland Analysis Platform | US public domain | LANDFIRE; MRLC; USDA ARS |
| Recent surface colour (optional) | Copernicus Sentinel-2 L2A, through Element 84 Earth Search | Copernicus Sentinel data terms (free, with credit) | Contains modified Copernicus Sentinel data |
| Snow cover | NASA NSIDC DAAC, MODIS MOD10A1 v61, through NASA GIBS | Free, with credit | NASA NSIDC DAAC |
| City street trees | City of Lincoln, Nebraska; City of Cambridge, Massachusetts | City open-data terms; PDDL 1.0 (Cambridge) | City of Lincoln; City of Cambridge |
| Road age, cracks and traffic (Road Memory) | [FHWA Highway Performance Monitoring System](https://www.fhwa.dot.gov/policyinformation/hpms.cfm) 2024, reported by the states | US public domain | Federal Highway Administration |
| Architecture facts | [Wikidata](https://www.wikidata.org/) | CC0 1.0 | Wikidata |
| Place photographs and wall colours | [Wikimedia Commons](https://commons.wikimedia.org/) authors (only CC BY, CC BY-SA, CC0 and public-domain files) | Each file's own licence | Each author, as kept with the photo |
| Street photographs | KartaView and Panoramax contributors | CC BY-SA 4.0 | Each author |
| Land-cover labels to train the aerial eye (training only, never in the game) | [ESA WorldCover 2021 v200](https://esa-worldcover.org/) | CC BY 4.0 | © ESA WorldCover project 2021 / Contains modified Copernicus Sentinel data (2021) processed by ESA WorldCover consortium |

## Live data while you drive

| Data | Maker | Licence | Credit line |
|---|---|---|---|
| Weather, air quality, sea and waves | [Open-Meteo](https://open-meteo.com/) (with Copernicus CAMS for air quality) | Data [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/); the free API is for non-commercial use, which OSDS is | Weather data by Open-Meteo.com |
| Airport weather | NOAA Aviation Weather Center METAR; NWS observations through Iowa Environmental Mesonet; NOAA GOES | US public domain | NOAA |
| Tides | NOAA CO-OPS water levels | US public domain | NOAA |
| Aircraft (off in 2.0.3; no data is fetched) | [adsb.lol](https://adsb.lol/) | [ODbL 1.0](https://opendatacommons.org/licenses/odbl/1-0/) | adsb.lol |
| Traffic counts, lanes, road roughness | FHWA Highway Performance Monitoring System; US Census geocoder | US public domain | FHWA; US Census Bureau |

## Recorded drive data (tests only)

| Data | Maker | Licence | Where it is |
|---|---|---|---|
| Four 30 s excerpts of a 2018 Honda Odyssey drive (speed, steering wheel angle, side acceleration, road roll), from [commaSteeringControl](https://github.com/commaai/comma-steering-control) | comma.ai, Copyright (c) 2023 | [MIT](data/telemetry/comma-odyssey2018/README.md) | `data/telemetry/comma-odyssey2018/`, read by the vehicle tests |

## Cars

All car models are from [Sketchfab](https://sketchfab.com/) under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), except the Mini Cooper S, which is the [CARLA](https://carla.org/) Team's Mini (CC BY 4.0). The 1987 Camaro IROC-Z wears "1985 Chevrolet Camaro IROC-Z" by Tony. The game fits, rigs and re-materials them, hides maker badges and paints maker marks out of the textures. Car names and brands are trademarks of their owners and are not licensed. Details: [`licenses/Traffic models.txt`](licenses/Traffic%20models.txt).

| Car | Model and author |
|---|---|
| Mazda MX-5 Miata (NB), the player's car | ["Mazda MX-5 (NB) convertible HQ interior"](https://sketchfab.com/3d-models/mazda-mx-5-nb-convertible-hq-interior-5d103c567bee4c61ad66f04562049933) by [Nieve5677 (niev)](https://sketchfab.com/niev) |
| 1965 Ford Mustang | ["1965 Ford Mustang Convertible"](https://sketchfab.com/3d-models/1965-ford-mustang-convertible-05f2a294087541ab82f681136d134344) by [Kristian LaGrange](https://sketchfab.com/kristian123) |
| Porsche 911 Carrera S (992) | ["Porsche 911 992 Carrera S"](https://sketchfab.com/3d-models/porsche-911-992-carrera-s-318cfb7279a94e8f96095ec0236f02ad) by [Nieve5677 (niev)](https://sketchfab.com/niev) |
| Stock Car (race car) | ["Custom Gen 4 Stock Car"](https://sketchfab.com/3d-models/custom-gen-4-stock-car-1154e18cb5c8404faa0285b713d3a7a2) by [SpeedX06](https://sketchfab.com/SpeedX06), who credits a friend, Tristan, for the head and tail lights; changed: scaled, wheelbase fitted, tyre lettering painted out, recoloured, steering wheel lowered or replaced, cabin refitted for OSDS |
| Open-Wheel Car (race car) | ["Fictional American Formula Oval"](https://sketchfab.com/3d-models/fictional-american-formula-oval-d158463844f44f6595644b3ce3ea68f7) by [CarlosCG31](https://sketchfab.com/CarlosCG31); changed: scaled, turned, tyre lettering painted out, steering wheel lowered or replaced, cabin refitted for OSDS |
| Endurance Prototype (race car) | ["Le Mans Prototype"](https://sketchfab.com/3d-models/le-mans-prototype-8f711f4dc62648fb8b9d5b3c6c1ec931) by [mudkipz321](https://sketchfab.com/mudkipz321); changed: scaled, wheelbase and width fitted, colours restored, names and marks removed, steering wheel lowered or replaced, cabin refitted for OSDS |
| GT1 Race Car | ["2000's GT1 Race Car"](https://sketchfab.com/3d-models/2000s-gt1-race-car-9231bfaf8f084c079873ffdd01307e88) by [Exotic](https://sketchfab.com/Exotic_Artist); changed: turned, wheels joined, cabin lining moved inside the paint, steering wheel lowered or replaced, cabin refitted for OSDS |
| Formula Car (race car) | ["Formula F222 Ultimate"](https://sketchfab.com/3d-models/formula-f222-ultimate-de780743451748d6b5567b1e190c7908) by [CarlosCG31](https://sketchfab.com/CarlosCG31); changed: turned, wheels joined, plain colours, steering wheel lowered or replaced, cabin refitted for OSDS |
| Honda Accord | ["2018 Honda Accord"](https://sketchfab.com/3d-models/2018-honda-accord-54c227442c4b42dfbaa25e474ad9d736) by [roflowhale](https://sketchfab.com/roflowhale) |
| Honda CR-V | ["2025 Honda CR-V 1.5 VTEC Turbo CVT"](https://sketchfab.com/3d-models/2025-honda-cr-v-15-vtec-turbo-cvt-91c6673859444597bf006a0ef8570005) by [Palma123 JAAT](https://sketchfab.com/palma123.jaat) |
| Chevrolet Tahoe | ["Chevrolet Tahoe Suv"](https://sketchfab.com/3d-models/chevrolet-tahoe-suv-39b86984238941b0b6a46da6a8c31907) by [maznalamri80](https://sketchfab.com/maznalamri80) |
| Honda Odyssey | ["Honda Odessey"](https://sketchfab.com/3d-models/honda-odessey-175ce6fbbb11469ab068965ce4854554) by [MattDoesBlender](https://sketchfab.com/MattDoesBlender) |
| Tesla Model 3 | ["Tesla M3 model"](https://sketchfab.com/3d-models/tesla-m3-model-3a602469d7874d1397efa67182198705) by [wintrez](https://sketchfab.com/wintrez) |
| Parked cars | ["Generic passenger car pack"](https://sketchfab.com/3d-models/20f9af9b8a404d5cb022ac6fe87f21f5) by Comrade1280 |

The car physics are calibrated against published road tests (Car and Driver, Motor Trend, Edmunds and others), as listed for each car in [docs/cars.md](docs/cars.md). We use only their published numbers.

## Textures, sky and trees

| Asset | Maker | Licence |
|---|---|---|
| Asphalt Floor, Grass Ground, Sandy Gravel 02 (Dario Barresi), Jølcham Oak Bark 01, Pine Tree 01 | [Poly Haven](https://polyhaven.com/) | [CC0](https://polyhaven.com/license) |
| Porch, yard and driveway objects (`data/art/props`): chairs, benches, planters, trash can, barrel, propane tank, picnic table, covered car and more | [Poly Haven](https://polyhaven.com/models) | CC0 |
| Props of 4.4 (`data/art/props`, listed in `data/knowledge/assets/world-props.json`): generator, benches, boulders, rocks, tool cart and chests, storage cart, hand truck, jerrycan, flood lights, fire pit, hose, sprinkler and watering can, by Rico Cilliers, Jenelle van Heerden, Dario Barresi, Greg Zaal, James Ray Cock, Savva Zakharov, John Hutcheson, Yann Kervran, Jule Bielitz, Mutanzom3D, Sean Buckley, Stuart Attenborrow, Sebastian Platen, Kuutti Siitonen, Amal Kumar and Charles Nderitu | [Poly Haven](https://polyhaven.com/models) | CC0 |
| Cows and dogs (`data/art/props`) | [Microsoft Rocketbox](https://github.com/microsoft/Microsoft-Rocketbox), Copyright (c) 2020 Microsoft | MIT |
| Sky: Kloofendal 48d Partly Cloudy, Kloofendal 43d Clear (Greg Zaal) | [Poly Haven](https://polyhaven.com/) | CC0 |
| Building material scans (the Material layer atlas): Grey Plaster, Painted Concrete, Concrete, Weathered Plank Siding, Box Profile Metal Sheet, Corrugated Iron, Rusty Metal, Grey Roof Tiles | [Poly Haven](https://polyhaven.com/), fetched by `scripts/fetch-cc0.ps1` | [CC0](https://polyhaven.com/license) |
| Ground scans baked into the detail kit (`data/art/detail-kit`): Dry Ground Rocks, Coast Sand 01, Forest Leaves 02, Leafy Grass, Gravel Ground 01, Rocks Ground 02, Farm Soil, Dry Ground 01, Rocky Terrain 02, Rock Face, Rock Face 03, Forrest Ground 01 and 03, Sandy Gravel 02, Sandstone Cracks, Ganges River Pebbles, Grass Ground, Aerial Grass Rock, Rocks Ground 05, Red Laterite Soil Stones, Lichen Rock | [Poly Haven](https://polyhaven.com/) | CC0 |
| Ground scans baked into the detail kit: Grass001, Grass003, Grass004, Grass007, Ground037 | [ambientCG](https://ambientcg.com/) | CC0 |
| Grass and weeds on the plant sheet (`data/art/plants/grass-cards.png`, rendered by `lab/grass-cards`): Grass Medium 01 and 02, Dandelion 01, Weed Plant 02, Celandine 01, Nettle Plant | [Poly Haven](https://polyhaven.com/) | [CC0](https://polyhaven.com/license) |
| Street oak mesh | [Innerscene](https://www.innerscene.com/tools/library/3d-parts/oak-street-tree-detailed-leaves-a273fef9) | CC0 |
| People on sidewalks and at race tracks (`data/art/people`, off by default in 4.4): avatars and movements, posed, with fewer triangles, packed textures, and prints and logos removed | [Microsoft Rocketbox](https://github.com/microsoft/Microsoft-Rocketbox), Copyright (c) 2020 Microsoft | [MIT](licenses/Rocketbox%20people%20(MIT).txt) |
| Building facades | ["Free Urban Textures"](https://opengameart.org/content/free-urban-textures-buildings-apartments-shop-fronts) by Scouser, OpenGameArt | CC0 |
| Foliage | [paramecij's vegetation base texture pack](https://opengameart.org/content/paramecijs-vegetation-base-texture-pack), OpenGameArt | CC0 |
| Tree crowns, leaf and needle sprays (`data/art/trees`: `crown-*.glb`, `cluster-*.png`, `spray-*.png`) | Ours, drawn and built by `lab/leaf_art.py`, `lab/trees/twigs.py` and `lab/tree_crowns.py` | MIT, like the repository |
| Fine-detail kit | Made with Stable Diffusion XL (see [AI models](#ai-models)) | Ours, made under CreativeML Open RAIL++-M |

## CARLA art (street furniture, road-work and yard props, fences, near trees, guard rails, roadside plants, facade textures, the Mini)

From the [CARLA simulator](https://carla.org/)'s content, by the CARLA Team (Computer Vision Center, Barcelona, and contributors), under the [Creative Commons Attribution 4.0](https://creativecommons.org/licenses/by/4.0/) licence. Source: `bitbucket.org/carla-simulator/carla-content`, branch `ue5-dev`; fetched into `Content/Carla/` by `scripts/fetch-carla.ps1` (not kept in this repository); the licence text is copied to `Content/Carla/LICENSE.txt`, and the packaged game carries `licenses/CARLA.txt` and a line in its `CREDITS.txt`. What is used and how it is changed:

- **Traffic-signal poles, bases and mast arms:** placed by OSDS's own rules at the signalised junctions it finds on OpenStreetMap roads; our own signal heads and lamps hang from the CARLA arms.
- **Roadside grass and bushes:** 83 models chosen per climate band (`data/carla/props.json`, made by `scripts/carla-catalog.py`) and placed along rural road edges.
- **Near trees:** the red oak, white ash (in leaf, and bare for winter) and spruce-like pine models (`data/carla/props.json`, kinds `tree_leaf`, `tree_bare`, `tree_pine`), scaled to each tree's measured height and crown and drawn with our own material, tinted to match our far trees.
- **Guard rails:** one W-beam model, set to US height and post spacing and drawn in our own steel material, where our rules or OpenStreetMap put a rail.
- **Brick and concrete-weathering textures:** used as a ratio over each wall's own colour in the building shader.
- **Street, road-work, yard and paddock props (4.3):** cones, drums, ROAD WORK stands, arrow boards, portable toilets, roll-off and front-load dumpsters, trash bags, pallets, barrels, boxes, litter, planters, storm-drain grates, hay bales, boulders, blank billboard frames, rail, wire, board, picket and chain-link fences, jersey, crowd and water barriers, crash-cushion barrels, a flagpole, and yard grills, dog houses, swings, chairs, tables and a gnome. Placed by the asset knowledge map (`data/knowledge/assets/carla.json`, made by `scripts/carla-asset-map.py`; rules in `docs/asset-map.md`), which lists every CARLA asset with what OSDS does with it. Some are scaled to US sizes (fences in height only); billboard faces are left blank. The Light install carries part of them, the Full install all of them.
- **More street things (4.4):** sidewalk scaffolds, steel bollards, concrete barrier blocks, four masonry wall panels, a park wall, a solar-powered roadside pole and a small ground cabinet (the foot of a signal pole), listed in `data/knowledge/assets/more.json`. Boulders are scaled for front lawns.
- **The Mini Cooper model:** exported from Unreal to glTF with baked materials; badges and tyre lettering painted out or removed (`scripts/osds-cars/debadge_carla_mini.py`); the round screen and the driver's dials drawn new for 4.0 (`authoring/cars/mini_screens.py`).

Only the models the game places are packaged. No brand names or logos are taken.

## Fonts

| Font | Maker | Licence |
|---|---|---|
| [Overpass](https://github.com/RedHatOfficial/Overpass) (menus, HUD and the OSDS logo letters) | Delve Withrington and the Overpass Project Authors, for Red Hat | [SIL OFL 1.1](licenses/Overpass%20font%20(OFL-1.1).txt) |
| Roboto (Unreal Engine's default font) | Christian Robertson, Google | Apache 2.0 |

## Engine, libraries and tools

| Software | Maker | Licence | Use |
|---|---|---|---|
| [Unreal Engine 5.8](https://www.unrealengine.com/) | Epic Games | [Unreal Engine EULA](https://www.unrealengine.com/eula) | Renderer, Chaos physics, audio, input. Made with Unreal® Engine; Unreal® is a trademark or registered trademark of Epic Games, Inc. |
| Unreal plugins: Enhanced Input, GameInput, NVIDIA Reflex, NNERuntimeORT | Epic Games, Microsoft, NVIDIA | Shipped with Unreal Engine, under its EULA and the notices in the engine | Controls, wheel and pad input, low input delay, AI models |
| [AMD FSR Upscaling Unreal Engine plugin 4.1.2](https://gpuopen.com/learn/ue-fsr/) (FSR SDK 2.4.0) | Advanced Micro Devices, Inc. | MIT ([`licenses/AMD FSR.txt`](licenses/AMD%20FSR.txt), also `Plugins/FSR/LICENSE.txt`) | A choice of upscaler in Settings (TSR is the default), and frame generation, off by default (`osds.Graphics.FrameGen`). In `Plugins/FSR`: the plugin's source, shaders and AMD's signed D3D12 DLLs; documentation, Vulkan and unused DLLs left out |
| [Bun](https://bun.com/) | Oven | MIT ([`licenses/bun.txt`](licenses/bun.txt)) | Runs the map helper |
| [@mapbox/martini](https://github.com/mapbox/martini) | Mapbox | ISC | Terrain meshes |
| [@mapbox/vector-tile](https://github.com/mapbox/vector-tile-js), [pbf](https://github.com/mapbox/pbf), point-geometry | Mapbox | BSD 3-Clause; ISC (point-geometry) | Reads the map tiles |
| [earcut](https://github.com/mapbox/earcut) | Mapbox | ISC | Polygon triangles |
| [fast-png](https://github.com/image-js/fast-png), iobuffer | Michaël Zasso (image-js) | MIT | PNG images |
| [geotiff.js](https://github.com/geotiffjs/geotiff.js) | EOX IT Services | MIT | Elevation files |
| [laz-perf](https://github.com/hobuinc/laz-perf) | Hobu | Apache 2.0 | Lidar point clouds |
| [proj4js](https://github.com/proj4js/proj4js), wkt-parser, mgrs | Proj4js authors | MIT | Map projections |
| h5wasm | NIST | NIST statement and HDF5 licence ([`licenses/h5wasm-HDF5.txt`](licenses/h5wasm-HDF5.txt)) | HDF5 files |
| pako, fflate, zstddec, lerc, float16, quick-lru, web-worker, xml-utils, parse-headers, protocol-buffers-schema, resolve-protobuf-schema | Their authors (see [`licenses/`](licenses/)) | MIT, Apache 2.0 (lerc: Esri; web-worker), CC0 (xml-utils) | Helper support code |

Licence texts for all of these are in [`licenses/`](licenses/).

## Engine sound recordings

The game plays no engine recordings by others. It ships order levels measured from these recordings (`data/sound/reference/*.json`), which the engine-sound test compares each car's voice with, and the team listened to them while tuning. Full texts and notes: [`licenses/Engine sound recordings.txt`](licenses/Engine%20sound%20recordings.txt).

| Recording | Maker | Licence | Used for |
| --- | --- | --- | --- |
| [Miata Start and Stop Exterior (Freesound 523352)](https://freesound.org/people/TurboTheSergal/sounds/523352/) | TurboTheSergal | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | Idle order levels for the three NB Miatas |
| [Miata Start and Stop (Freesound 523351)](https://freesound.org/people/TurboTheSergal/sounds/523351/) | TurboTheSergal | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | The cabin idle check in `OSDS.Audio.InlineFour` (since 2.0) |
| [Corvette C5 INOX 2001 (Freesound 360451)](https://freesound.org/people/Galarne/sounds/360451/) | Galarne | [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) | Idle order levels for the C8 (same small-block family) |
| [1974 Camaro Engine Start and Takeoff (Freesound 369522)](https://freesound.org/people/alelizama/sounds/369522/) | Estudio Mantra (alelizama) | [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) | Idle order levels for the 1987 Camaro (same small-block family) |
| [Car Engine Contact Recording, Mini Cooper S 2019 (Freesound 669623)](https://freesound.org/people/TheLittleCrow/sounds/669623/) | TheLittleCrow | [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) | Listening reference for the Mini's voice and turbo |
| [Turbo Spooling and Blow Off (Freesound 659544)](https://freesound.org/people/EwanPenman11/sounds/659544/) | EwanPenman11 | [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) | Listening reference for the blow-off |

Recorded loop banks (`data/sound/engines/`) carry their own credit and licence in their `bank.json`; a bank recorded by the project owner is CC BY 4.0 under the project.

## Nature sound recordings

Birds, geese, coyotes, frogs, a cricket, wind, rain, a stream, surf and thunder (`data/sound/nature/`, 40 files): [National Park Service](https://www.nps.gov/subjects/sound/gallery.htm) recordings, US public domain, cut, cleaned and looped for OSDS. Green tree frogs: NPS / Theresa Thom. The stream, surf and rain hold code-made noise shaped after the recordings. The National Park Service does not endorse OSDS. Every recording's link is in [`licenses/NPS nature sounds.txt`](licenses/NPS%20nature%20sounds.txt); the changes to each file are in `data/sound/nature/manifest.json`. Both NPS sound pages say that their files are in the public domain and ask for credit; their words, read on 23 December 2026, are in the same file.

## The intro film

The intro film (`Content/Movies/OsdsIntro.mp4`) is our own: every picture was recorded in the game, and the music and sounds were made from nothing by `lab/film/make_sound.py`. MIT, like the code.

## Logo and brand

The OSDS logo, icon and brand kit ([`docs/brand/`](docs/brand/README.md)) are our own work, under the MIT License like the rest of the repository. We drew every mark ourselves; no logo from another project was traced or copied.

| Work | Maker | Licence | Use |
|---|---|---|---|
| [logo-design Agent Skill](https://github.com/kaankiziltug/logo-design-skill) | kaankiziltug | MIT | The design method, test list and delivery list we followed to make the logo. We did not use or ship its reference logos (they belong to their owners). |
| [Overpass](https://github.com/RedHatOfficial/Overpass) | Delve Withrington and the Overpass Project Authors, for Red Hat | [SIL OFL 1.1](licenses/Overpass%20font%20(OFL-1.1).txt) | The letters of the wordmark, turned into outlines. The OFL lets a logo use the font. |
| [fontTools](https://github.com/fonttools/fonttools) | Just van Rossum and the fontTools authors | MIT | Turns the Overpass letters into SVG outlines (`authoring/brand/make_brand.py`, a build tool; not shipped) |
| [Pillow](https://python-pillow.org/) | Jeffrey A. Clark and contributors | MIT-CMU (HPND) | Scales the icon images and writes the `.ico` file (build tool; not shipped) |

## Named in our research, not used now

These are named in our research notes, but no code in the game or its tools uses them now. When one is used, it moves into the tables above with its credit:

- USDA Forest Service TreeMap.
- ambientCG materials (CC0).

Did we miss you, or credit your work wrongly? Please [open an issue](https://github.com/simcruisegame/osds/issues) and we will fix it.
