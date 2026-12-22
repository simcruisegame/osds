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

## Ground photographs of states, counties and cities

`data/imagery/sources.json` is our own list (MIT) of public photographs. The photographs are not in this folder: the game asks each maker's server for the places you drive, and keeps them on your PC with a note of the credit. This table is made from the list by `scripts/imagery-credits.py`. OSDS cuts the pictures to map tiles, matches their colours and fades parked cars.

<!-- ground photographs: start (scripts/imagery-credits.py) -->
| Place | Years, pixel | Credit | Licence |
|---|---|---|---|
| Indiana (`in_current`) | 2022-2026, 15 cm | Indiana Geographic Information Office | [CC0 1.0](https://registry.opendata.aws/in-imagery/) |
| Kentucky (`ky_phase3`) | 2022-2024, 7.62 cm | KyFromAbove, Kentucky Division of Geographic Information (KyFromAbove Partners), changed by OSDS | [Public domain with attribution](https://registry.opendata.aws/kyfromabove/) |
| Missouri (`mo_2023_2024`) | 2023-2024, 15 cm | Missouri Spatial Data Information Service (MSDIS), changed by OSDS | [CC BY 4.0](https://registry.opendata.aws/mo-gis-imagery/) |
| New Jersey (`nj_2025_cog`) | 2025, 15.24 cm | Source: NJ Office of Information Technology, Office of GIS. Derived product: cropped, recoloured and cars faded by OSDS | [NJGIN Data Policy (free public use)](https://geoapps.nj.gov/njgin/documents/NJGIN_Disclaimer.pdf) |
| North Carolina (`nc_latest`) | 2024-2027, 15.24 cm | NC OneMap (2019). North Carolina Department of Information Technology, Enterprise Data Office, Center for Geographic Information and Analysis. Available at www.nconemap.gov. | [NC OneMap free and unrestricted use](https://www.nconemap.gov/pages/terms) |
| Connecticut (`ct_2023`) | 2023, 7.62 cm | State of Connecticut GIS Office / CT ECO | [No restrictions (state metadata)](https://cteco.uconn.edu/download/metadata/CT_ortho_2023_metadata.htm) |
| Massachusetts (`ma_2025`) | 2025, 15 cm | MassGIS | [No restrictions (MassGIS)](https://www.arcgis.com/home/item.html?id=a3bbd504c80746ac9aedc7b5ca4e0d00) |
| Massachusetts (`ma_2023`) | 2023, 15 cm | MassGIS | [No restrictions (MassGIS)](https://www.arcgis.com/home/item.html?id=6c7009c789354573a42af7251fb768a4) |
| Rhode Island (`ri_2026`) | 2026, 7.62 cm | University of Rhode Island Environmental Data Center, RIGIS, Rhode Island Department of Transportation, changed by OSDS | [CC BY 4.0](https://www.arcgis.com/home/item.html?id=62afcbf0ddd04ed6b0707fdeac58184b) |
| New Hampshire (`nh_2021_2022`) | 2021-2022, 15.24 cm | NH GRANIT | [No use limits (state metadata)](https://www.arcgis.com/home/item.html?id=00733f77f3244d7b8c057b77f879701e) |
| Pennsylvania (`pa_pema_2021_2023`) | 2021-2023, 15.24 cm | Pennsylvania Emergency Management Agency (PEMA) / PASDA | [No restrictions (metadata)](https://www.pasda.psu.edu/uci/FullMetadataDisplay.aspx?file=PEMA_Cycle2_2022.xml) |
| Washington, DC (`dc_2025`) | 2025, 8 cm | DC Office of the Chief Technology Officer, changed by OSDS | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0) |
| Maryland (`md_3in`) | 2020-2025, 7.62 cm | MD iMAP, DoIT; State of Maryland. Changed by OSDS | [State of Maryland terms (free, metadata kept)](https://www.arcgis.com/home/item.html?id=696f34fa05784ac6b1db6238c2c82425) |
| Maryland (`md_6in`) | 2023-2025, 15.24 cm | MD iMAP, DoIT; State of Maryland. Changed by OSDS | [State of Maryland terms (free, metadata kept)](https://www.arcgis.com/home/item.html?id=7ff8fee809dd4afcab7fbea0916e4ebe) |
| Virginia (`va_vbmp_most_recent`) | 2023-2026, 30 cm | Virginia Geographic Information Network (VGIN) and the Virginia Base Mapping Program (VBMP) | [CC0 1.0](https://vgin.vdem.virginia.gov/pages/cl-vgin-data-usage) |
| New York City (`nyc_2018`) | 2018, 15 cm | © City of New York, changed by OSDS | [CC BY 4.0](https://maps.nyc.gov/tiles/) |
| Maine (`me_regional_2021`) | 2021, 7.5 cm | Maine GeoLibrary | [No restrictions (state metadata)](https://gis.maine.gov/image/rest/services/Regional/orthoRegional2021/ImageServer/info/metadata) |
| Maine (`me_south_portland_2022`) | 2022, 7.5 cm | Maine GeoLibrary; U.S. Geological Survey | [No use limits (state metadata)](https://gis.maine.gov/image/rest/services/Municipal/orthoMunicipalSouthPortland2022/ImageServer/info/iteminfo?f=json) |
| Maine (`me_york_2022`) | 2022, 7.5 cm | Maine GeoLibrary; U.S. Geological Survey | [No use limits (state metadata)](https://gis.maine.gov/image/rest/services/Municipal/orthoMunicipalYork2022/ImageServer/info/iteminfo?f=json) |
| Maine (`me_gorham_2022`) | 2022, 7.5 cm | Maine GeoLibrary; U.S. Geological Survey | [No use limits (state metadata)](https://gis.maine.gov/image/rest/services/Municipal/orthoMunicipalGorham2022/ImageServer/info/iteminfo?f=json) |
| Maine (`me_ogunquit_2022`) | 2022, 7.5 cm | Maine GeoLibrary; U.S. Geological Survey | [No use limits (state metadata)](https://gis.maine.gov/image/rest/services/Municipal/orthoMunicipalOgunquit2022/ImageServer/info/iteminfo?f=json) |
| Maine (`me_belfast_2022`) | 2022, 7.5 cm | Maine GeoLibrary; U.S. Geological Survey | [No use limits (state metadata)](https://gis.maine.gov/image/rest/services/Municipal/orthoMunicipalBelfast2022/ImageServer/info/iteminfo?f=json) |
| Maine (`me_skowhegan_2022`) | 2022, 15 cm | Maine GeoLibrary; U.S. Geological Survey | [No use limits (state metadata)](https://gis.maine.gov/image/rest/services/Municipal/orthoMunicipalSkowhegan2022/ImageServer/info/iteminfo?f=json) |
| Maine (`me_caribou_2022`) | 2022, 15 cm | Maine GeoLibrary; U.S. Geological Survey | [No use limits (state metadata)](https://gis.maine.gov/image/rest/services/Municipal/orthoMunicipalCaribou2022/ImageServer/info/iteminfo?f=json) |
| Maine (`me_presque_isle_2022`) | 2022, 15 cm | Maine GeoLibrary; U.S. Geological Survey | [No use limits (state metadata)](https://www.arcgis.com/sharing/rest/search?q=Maine%20orthoimagery%20municipal%202022%20Presque&f=json) |
| Arkansas (`ar_9in_2023`) | 2023, 20 cm | Arkansas GIS Office | [Free of known copyright restrictions](https://www.arcgis.com/home/item.html?id=d6f9216a30814a9f8075a96a9c11d9ff) |
| Texas (`tx_caparea_brazos_kerr_2021`) | 2021, 15 cm | Texas Geographic Information Office, CAPCOG and partners | [CC0 1.0](https://api.tnris.org/api/v1/collections/?limit=2000) |
| Texas (`tx_smith_county_2020`) | 2019-2020, 15 cm | Texas Geographic Information Office, Smith County 911 District | [CC0 1.0](https://api.tnris.org/api/v1/collections/?limit=2000) |
| Texas (`tx_caparea_mclennan_2020`) | 2020, 15 cm | Texas Geographic Information Office, CAPCOG and partners | [CC0 1.0](https://api.tnris.org/api/v1/collections/?limit=2000) |
| Texas (`tx_brazos_2019`) | 2019, 15 cm | Texas Geographic Information Office, Brazos 9-1-1 and partners | [CC0 1.0](https://api.tnris.org/api/v1/collections/?limit=2000) |
| Texas (`tx_caparea_2019`) | 2019, 15 cm | Texas Geographic Information Office, CAPCOG and partners | [CC0 1.0](https://api.tnris.org/api/v1/collections/?limit=2000) |
| Texas (`tx_east_texas_2018`) | 2018, 15 cm | Texas Geographic Information Office, East Texas Council of Governments, Smith County and partners | [CC0 1.0](https://api.tnris.org/api/v1/collections/?limit=2000) |
| Jefferson County, Colorado (`co_jefferson_drapp_2022`) | 2022, 15 cm | DRCOG (Denver Regional Aerial Photography Project) and Jefferson County, Colorado, changed by OSDS | [CC BY 3.0](https://gisportal.jeffco.us/image/rest/services/DRAPP/DRAPP2022/ImageServer/info/iteminfo?f=json) |
| Wasatch Front, Utah (`ut_hro_2012_wasatch`) | 2012, 12.5 cm | Utah Geospatial Resource Center (UGRC) and the SGID, changed by OSDS | [CC BY 4.0](https://gis.utah.gov/documentation/policy/license/) |
| Boise, Idaho (`id_boise_2013`) | 2013, 15 cm | U.S. Geological Survey; INSIDE Idaho, University of Idaho Library | ["Public data" (no named licence)](https://insideidaho.org/arcgis/rest/services/imagery/boise_2013/ImageServer/info/iteminfo?f=json) |
| Moscow, Idaho (`id_moscow_2022`) | 2022, 7.62 cm | City of Moscow, Idaho; Access Geographic, LLC; INSIDE Idaho | ["Public data" (no named licence)](https://insideidaho.org/arcgis/rest/services/imagery/moscow_2022/ImageServer/info/iteminfo?f=json) |
| Lewiston, Idaho (`id_lewiston_2020`) | 2020, 7.62 cm | Nez Perce County; Aero-Graphics, Inc.; INSIDE Idaho | ["Public data" (no named licence)](https://insideidaho.org/arcgis/rest/services/imagery/lcvalleyid_2020/ImageServer/info/iteminfo?f=json) |
| Clarkston, Washington (`wa_clarkston_2018`) | 2018, 7.62 cm | Nez Perce County; Aero-Graphics, Inc.; INSIDE Idaho | ["Public data" (no named licence)](https://insideidaho.org/arcgis/rest/services/imagery/lcvalleywa_2018/ImageServer/info/iteminfo?f=json) |
| Culdesac, Lapwai and Peck, Idaho (`id_nezperce_cities_2018`) | 2018, 15.24 cm | Nez Perce County; Aero-Graphics, Inc.; INSIDE Idaho | ["Public data" (no named licence)](https://insideidaho.org/arcgis/rest/services/imagery/nezpercecountycities_2018/ImageServer/info/iteminfo?f=json) |
| Teton County, Idaho (`id_teton_2019`) | 2019, 15.24 cm | Teton County, Idaho; INSIDE Idaho | ["Public data" (no named licence)](https://insideidaho.org/arcgis/rest/services/imagery/tetoncounty_2019/ImageServer/info/iteminfo?f=json) |
| Sonoma County, California (`ca_sonoma_2013`) | 2013, 15.24 cm | Sonoma County Vegetation Mapping and LiDAR Program (sonomavegmap.org), University of Maryland, NASA grant NNX13AP69G; Watershed Sciences, Inc.; Tukman Geospatial LLC | [Unrestricted public use](https://socogis.sonomacounty.ca.gov/image/rest/services/Rasters/Ortho_SoCo_SonomaVeg_2013/ImageServer/info/iteminfo?f=json) |
| San Francisco Bay ports, California (`ca_sf_oakland_richmond_2025`) | 2025, 25 cm | NOAA National Geodetic Survey, Remote Sensing Division | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/75476) |
| Seattle waterfront, Washington (`wa_seattle_2022`) | 2022, 25 cm | NOAA National Geodetic Survey, Remote Sensing Division | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/68153) |
| Port of Anchorage, Alaska (`ak_anchorage_port_2025`) **Not used yet.** | 2025, 18 cm | NOAA National Geodetic Survey, Remote Sensing Division | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/77745) |
| Eureka, California (`ca_eureka_2019`) | 2019, 3.81 cm | City of Eureka Development Services; hosted by NOAA Office for Coastal Management | [No access limits (NOAA record)](https://www.fisheries.noaa.gov/inport/item/58883) |
| California coast (`ca_coast_2010_utm10`) | 2010-2011, 30 cm | NOAA Office for Coastal Management; California State Coastal Conservancy; Ocean Protection Council; JALBTCX | [No access limits (NOAA record)](https://www.fisheries.noaa.gov/inport/item/48416) |
| California coast (`ca_coast_2010_utm11`) | 2010-2011, 30 cm | NOAA Office for Coastal Management; California State Coastal Conservancy; Ocean Protection Council; JALBTCX | [No access limits (NOAA record)](https://www.fisheries.noaa.gov/inport/item/48416) |
| West Coast shore (`noaa_wc_20230123a`) | 2023, 24 cm | NOAA National Geodetic Survey | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/69185) |
| West Coast shore (`noaa_wc_20230124a`) | 2023, 24 cm | NOAA National Geodetic Survey | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/69185) |
| West Coast shore (`noaa_wc_20230124b`) | 2023, 24 cm | NOAA National Geodetic Survey | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/69185) |
| West Coast shore (`noaa_wc_20230125a`) | 2023, 24 cm | NOAA National Geodetic Survey | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/69185) |
| West Coast shore (`noaa_wc_20230125b`) | 2023, 24 cm | NOAA National Geodetic Survey | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/69185) |
| West Coast shore (`noaa_wc_20230126a`) | 2023, 24 cm | NOAA National Geodetic Survey | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/69185) |
| West Coast shore (`noaa_wc_20230127a`) | 2023, 24 cm | NOAA National Geodetic Survey | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/69185) |
| West Coast shore (`noaa_wc_20230129a`) | 2023, 24 cm | NOAA National Geodetic Survey | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/69185) |
| West Coast shore (`noaa_wc_20230204a`) | 2023, 24 cm | NOAA National Geodetic Survey | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/69185) |
| West Coast shore (`noaa_wc_20230206a`) | 2023, 24 cm | NOAA National Geodetic Survey | [CC0 1.0](https://www.fisheries.noaa.gov/inport/item/69185) |
| Matanuska-Susitna Borough, Alaska (`ak_matsu_2011`) **Not used yet.** | 2011, 30.48 cm | Matanuska-Susitna Borough, U.S. Geological Survey and partners; hosted by NOAA Office for Coastal Management | [No access or use limits (NOAA record)](https://www.fisheries.noaa.gov/inport/item/49491) |
| New Jersey shore (`usace_nj_coast_2020`) | 2020, 5 cm | USACE Joint Airborne Lidar Bathymetry Technical Center of eXpertise (JALBTCX), via NOAA Office for Coastal Management | [No access limits (NOAA record)](https://www.fisheries.noaa.gov/inport/item/59916) |
| Hermits Peak, New Mexico (`usfs_r3_hermits_peak_2022`) | 2022, 15.24 cm | USDA Forest Service, Southwest Region (R3), served by GTAC, changed by OSDS | [CC BY 4.0](https://catalog.data.gov/dataset/rgbi-post2000-usfs-r3-southwest-multires-public) |
| Storm areas (`noaa_eri_storm`) **Not used yet.** | 2005-2026, 15 cm | NOAA National Geodetic Survey, Remote Sensing Division. Altered by OSDS; no NOAA endorsement | [NOAA open data](https://registry.opendata.aws/noaa-eri/) |
| Hand-picked places (`openaerialmap_picked`) **Not used yet.** | 2022-2024, 11 cm | {maker named on the picture} and contributors of Open Imagery Network, changed by OSDS | [CC BY 4.0](https://openaerialmap.org/legal) |

Notices that go with every copy (the game also writes them beside the pictures it keeps):

> **`md_3in`**: Maryland Three Inch Imagery - Image Service. Credit: MD iMAP, DoIT. The Spatial Data, and the information therein, (collectively the "Data") is provided "as is" without warranty of any kind, either expressed, implied, or statutory. The user assumes the entire risk as to quality and performance of the Data. No guarantee of accuracy is granted, nor is any responsibility for reliance thereon assumed. In no event shall the State of Maryland be liable for direct, indirect, incidental, consequential or special damages of any kind. The State of Maryland does not accept liability for any damages or misrepresentation caused by inaccuracies in the Data or as a result to changes to the Data, nor is there responsibility assumed to maintain the Data in any manner or form. The Data can be freely distributed as long as the metadata entry is not modified or deleted. Any data derived from the Data must acknowledge the State of Maryland in the metadata.

> **`md_6in`**: Maryland Six Inch Imagery - Image Service. Credit: MD iMAP, DoIT. The Spatial Data, and the information therein, (collectively the "Data") is provided "as is" without warranty of any kind, either expressed, implied, or statutory. The user assumes the entire risk as to quality and performance of the Data. No guarantee of accuracy is granted, nor is any responsibility for reliance thereon assumed. In no event shall the State of Maryland be liable for direct, indirect, incidental, consequential or special damages of any kind. The State of Maryland does not accept liability for any damages or misrepresentation caused by inaccuracies in the Data or as a result to changes to the Data, nor is there responsibility assumed to maintain the Data in any manner or form. The Data can be freely distributed as long as the metadata entry is not modified or deleted. Any data derived from the Data must acknowledge the State of Maryland in the metadata.

> **`ut_hro_2012_wasatch`**: The data, including but not limited to geographic data, tabular data, and analytical data, are provided “as is” and “as available”, with no guarantees relating to the availability, completeness, or accuracy of data, and without any express or implied warranties. These data are provided as a public service for informational purposes only. You are solely responsible for obtaining the proper evaluation of a location and associated data by a qualified professional. UGRC reserves the right to change, revise, suspend or discontinue published data and services without notice at any time. Neither UGRC nor the State of Utah are responsible for any misuse or misrepresentation of the data. UGRC and the State of Utah are not obligated to provide you with any maintenance or support. The user assumes the entire risk as to the quality and performance of the data. You agree to hold the State of Utah harmless for any claims, liability, costs, and damages relating to your use of the data. You agree that your sole remedy for any dissatisfaction or claims is to discontinue use of the data.
<!-- ground photographs: end -->

## Ours: MIT

`data/art/ui/`, `data/assets/`, `data/brand/`, `data/carla/` (lists about CARLA's art, not the art), `data/cars/`, `data/imagery/` (a list; see above), `data/look/`, `data/physics/`, `data/racing/`, `data/sound/voices/`, `data/tuning/`, `data/test-places.json` and the other files of `data/knowledge/`. Published figures in them name their source.

## Outside this folder

- `Plugins/FSR/`: MIT, © Advanced Micro Devices, Inc.
- `licenses/`: the licence texts of the libraries we use.
- `lab/`: research. Some pictures there are adapted from photographs under CC BY-SA; each folder's README or receipt names the maker and the licence. They keep that licence. The map cut-outs in `lab/fixtures/` are under the ODbL (first table).
- CARLA's art (CC BY 4.0) is fetched when the game is built and is not in this repository: [CARLA.txt](../licenses/CARLA.txt).
- Unreal Engine belongs to Epic Games and is not in this repository. It has its own licence.
