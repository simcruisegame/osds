# Graphics plan: how a studio team would run "80 real at 30 fps" (December 2026)

Planning page for the graphics team. The lab notebook with the measure, the research table and the loop log is `docs/research/generative-realism.md`; this page is the plan that the loops follow.

## 1. What the game is

OSDS is a Windows PC driving game (UE 5.8, C++) that builds any US road at run time from open data: OSM and Overture roads and buildings, USGS elevation, NAIP aerial photos, NLCD land cover, climate tables. Target PC: i9-10885H, 32 GB, RTX 2070 Super Max-Q 8 GB (Turing, 28 W class laptop GPU). All work is local. Nothing is hand-built per place, so every graphics fix must be a rule that works at a Random US place.

## 2. How graphics work today

| Part | Today | Files |
|---|---|---|
| Light | Lumen GI and reflections (hardware RT on High and Ultra), virtual shadow maps, physical sky and volumetric clouds per pose | `Config/DefaultEngine.ini`, `Environment/OsdsGraphics.cpp`, `OsdsLiveSky`, `OsdsWeather` |
| Upscaling | TSR or DLSS SR preset K; Ultra = 100 % screen, High = 75 % | `FOsdsGraphics::Spec` |
| Camera | Auto exposure, local exposure, white balance, saturation; live `OSDS.Env.Look` | `Environment/OsdsEnvironment*.cpp` |
| Materials | Built in C++ with HLSL strings: asphalt, concrete, ground, foliage, buildings, props; CC0 detail photos; NAIP aerial on far ground | `World/OsdsWorldResources.cpp` |
| Content | Roads as ribbons, trees from land cover and aerial, buildings as extruded footprints, CARLA props | `World/OsdsTileBuilder.cpp`, `OsdsTrees.cpp`, `OsdsTileDetail.cpp` |
| AI | Real-ESRGAN detail on aerial tiles, offline on CPU; nothing per frame | `Live/OsdsNeuralDetail` |
| Season (new, this branch) | Bare deciduous trees by climate and month; concrete highways read from the aerial | `Knowledge/OsdsClimate.cpp`, `World/OsdsTrees.cpp`, `World/OsdsTileBuilder.cpp` |

## 3. Tools we have (checked 12 Dec 2026)

| Tool | Use | State |
|---|---|---|
| `scripts/realism.ps1` + `lab/realism/score.py` | Render the exact spot of a licensed street photo and score it | Works; 20 poses |
| `lab/realism/calibrate.py` (new) | Real-vs-real ceiling per pose, turns score into realness | Works, 11 poses calibrated |
| `lab/realism/align-pano.py` (new) | Turns a 360 photo to face the game camera | Works |
| `lab/realism/lookfit.py` (new) | Fits camera parameters to photos offline | Works; global fit overfits |
| `-OsdsRealismBuffers` (new) | Dumps HDR buffers next to each capture for the offline fit | Built, not yet run |
| `scripts/framecheck.ps1` | Frame time and 1 % lows per preset on test roads | Works |
| `scripts/preflight.ps1 -ShowWindow`, `scripts/gpu-wait.ps1` | Visible runs, one GPU job at a time | Works |
| `scripts/check.ps1` | Build plus headless tests | Works; slow when the PC is loaded |
| Built-in browser | Street View and Earth by eye only: no saving, no scraping, findings in my own words | Works |
| Blender MCP | Asset checks and previews | Available |
| Reviewer agents | art-director, lighting-director, materials-scientist, environment-artist, performance-engineer, ai-graphics-engineer | Available, read-only |
| Skills | `streamline-agent-skills:integrate-dlss-rr` (for the RR test), `performance-optimization`, `osds-pc-loop` | Available |
| Python | numpy, Pillow; scikit-image would not install on this Python, so SSIM stays in `score.py` | Partial |

## 4. Where we stand against the best

| Who | How they get real | What we can take |
|---|---|---|
| Forza Horizon 6 (2026) | Hand-built Japan, ray-traced GI and reflections on PC, hybrid reflections ([GamingBolt](https://gamingbolt.com/forza-horizon-6-graphics-analysis-an-absolute-masterclass-in-visual-fidelity), [TechSpot](https://www.techspot.com/article/3127-forza-horizon-6-optimization/), [forza.net](https://forza.net/news/forza-horizon-6-pc-experience)) | Hand-built content is not open to us; the lesson is the light and material quality bar |
| Microsoft Flight Simulator 2020 and 2024 | World from aerial photos; Blackshark.ai reads footprints, heights and vegetation from imagery and dresses buildings by local style ([TechCrunch](https://techcrunch.com/2020/08/17/meet-the-startup-that-helped-microsoft-build-the-world-of-flight-simulator)) | Closest model to us. Read materials and styles from the aerial per area, not one default |
| Research (EPE, REGEN, HyPER-GAN, DLSS 5) | A network repaints each frame | Too slow for a 2070 Max-Q, or non-commercial data, or RTX 50 only (sources in the notebook, section 3) |
| Meta-Sim, image-adaptive 3D LUT | Fit the generator or a light colour table to real photos | Our core method; costs nothing per frame |

Licences: everything we ship is our code plus OSM/Overture (ODbL), USGS, NAIP, NLCD (public domain), CC0 textures, CARLA (MIT/CC-BY). Panoramax photos (mostly CC-BY-SA) are used only to measure, and never shipped.

## 5. Gaps (from frames, Street View by eye, and the world team's 7 random places)

1. **Ground colour.** Pale, almost white ground where the aerial shows green fields and lawns (world team, 12 Dec).
2. **Season.** Green trees in winter photos; tan dormant grass missing. Leaf-off is now written; grass dormancy is partly there.
3. **Road surface type.** Concrete highways drawn as asphalt (fix written, not yet seen in a frame).
4. **Buildings.** One brick colour and plain boxes (world team). Roof and wall colours are in the aerial and NSI.
5. **Road furniture.** Light poles, overpass signs, cable barriers seen in the Nebraska Street View are thin or missing in the game.
6. **Camera.** One global look; the fit showed it must depend on place kind.
7. **Measure gaps.** No blind look test yet; no held-out Random US poses yet.
8. **Budget.** Nobody has measured which preset holds 30 fps on this PC since the 4.0 changes.

## 6. Original ideas, and baseline features

Ideas that fit a generated world:

- **The aerial is the palette.** Read the colour of every surface class (grass, soil, concrete, roof, crop) from the NAIP pixels under it, inside physical albedo limits, instead of one default per class. The concrete reader is the first case; ground and roofs are next. It fixes gaps 1, 3 and 4 at any place.
- **Analysis by synthesis.** Fit look and material parameters per place kind offline against real photos, and write them back as data (notebook section 4).
- **Residual map as the to-do list.** Per pose, show where the game differs most from the photo after the best camera fit. What the camera cannot fix is missing content, ranked by area of the frame.
- **Climate clock.** One function of climate class, latitude and month drives leaf-off, grass dormancy, snow cover and haze.

Baseline features a modern driving game has (to check one by one, not assumed): ray-traced or high-quality reflections on cars, wet roads with puddles, night with real headlight and street light, soft contact shadows, motion blur, HDR output, LODs without visible pop, a photo mode.

## 7. Ranked plan (each item has its test)

| # | Item | Test that says it worked |
|---|---|---|
| 1 | Verify the two written fixes (leaf-off, concrete) | Before and after captures on all 20 poses; realness rises on winter and concrete poses, no pose drops more than 2 points; I look at each frame |
| 2 | Measure the budget | `framecheck.ps1` at Ultra, High and Ultra+DLSS; pick the highest with 1 % low at or above 30 fps |
| 3 | Ground colour from the aerial (with the world team, who found it) | On the 7 random places plus the 20 poses, mean ground colour within 15 % of the aerial at the same spot; realness up |
| 4 | Look fit per place kind (H1) | Fit on half the poses, held-out realness up 5 points or more |
| 5 | Material albedo fit inside physical limits (H2) | Same split, held-out up, nothing outside measured albedo ranges |
| 6 | Residual map tool | Lists the top 3 missing things per pose; check by eye that they are real gaps |
| 7 | Road furniture from the residual list (light poles, overhead signs, barriers) | Residual area down at the affected poses |
| 8 | DLSS 4.5 Ray Reconstruction A/B | Lumen noise lower in still frames and cost under 2 ms, else drop |
| 9 | Blind look test | Fool rate reported on 10 poses |

Gate for "done": mean realness at or above 80 on the held-out poses and Random US poses, at the preset from item 2, with frames posted.

## 8. Look targets from an image model (12 Dec 2026, read by eye only)

Two game frames from the world team's places (Nebraska plains, Asheville mountains) went through Google Flow (Nano Banana 3), with the instruction to keep the framing and make them look like a real dashcam photo of that spot in mid-October. The outputs are look targets read by eye. They are not kept in the repo and not used to train anything. Measured on the two outputs (sRGB means over a field or road patch):

| What | Game | Photoreal edit | Change |
|---|---|---|---|
| Field beside the road (Nebraska) | (208, 204, 174) | (119-146, 109-120, 77-84) | ground about 3x too bright in linear light; must be darker than the sky |
| Sky near the zenith (Nebraska) | (132, 185, 219) | (158, 185, 217) | close; real sky a little paler, with high thin cloud |

Ranked changes (owner in brackets):

1. Ground brightness and colour from the aerial: green pasture and golden stubble, darker than the sky (graphics, item 3 above).
2. Forest structure: tall straight trunks with a high canopy, colour varying tree by tree in autumn, leaf litter on banks and road edges (world for species and height; graphics for leaf colour by season).
3. Far hills: forested ridges, not bare pale slopes (same cause as 1, on the far landscape).
4. Road furniture: utility poles with sagging wires, wire fences on wooden posts, irrigation pivots (world scatter).
5. Road surface: older asphalt with patches, darker wheel paths, gravel shoulder, faded lines (graphics: the asphalt material already has these, so check the parameters on rural roads).
6. Light under trees: dappled sun on the road; game shadows on the bank read blue (graphics: shadow tint and sky light).
7. Camera: the edit puts the horizon near the middle with a wider view; the game frame is mostly sky above a tall dashboard (camera team).
8. Two plain white pillars on the Asheville road are not in the edit, nor on the aerial (world: likely a wrong object).

## 9. Fine detail up close (Owner ask, 12 Dec 2026)

Already in the materials: road cracks and crack sealing, patches, tar snakes, oil drip line, wheel-path polish, concrete joints; ground grass field (micro, meso and blade shells near the car), triplanar grain and mottling on steep banks, dormant grass, snow. Gaps and plan. Costs are GPU time at the Ultra preset on this PC, all (estimate) until measured with `-OsdsRealismPerf`; every item is a rule from data, so it works at any US place.

| # | Detail | How (generic) | Cost | Test |
|---|---|---|---|---|
| D1 | Tyre tracks and skid marks on roads | World thread writes VC.b masks (braking zones, junctions); the asphalt shader darkens and polishes there | < 0.05 ms | Junction and stop-line frames show marks; none on straight empty road |
| D2 | Dust and dirt at road edges | Edge darkening from the verge's soil colour, stronger on unkerbed rural roads and in dry climates | < 0.05 ms | Rural poses: edge band 1-2 m in the soil's hue; residual map smaller at the edge |
| D3 | Ground micro relief near the car | Parallax occlusion on soil, gravel and dry grass within 25 m, height from the CC0 detail sets | 0.5-1.0 ms | Grazing-light frames show stones casting shadows; frame time within budget |
| D4 | Pebbles, stones and rock outcrops | Pebbles as a shader layer on bare soil; outcrops on slopes over 35 degrees coloured by geology (USGS state geologic map) | 0.2 ms shader; outcrop meshes are the world scatter | Mountain and desert poses: rock where slope and geology say; none on lawns |
| D5 | Leaf litter and needles | Under broadleaf canopy in autumn and winter, needles under conifers, from the tree layer's canopy mask and month | < 0.1 ms | Asheville and Minnesota: brown litter at banks and edges in October |
| D6 | Gravel road ruts and potholes | Two wheel ruts and a crown on unpaved ribbons, puddles in ruts when wet | < 0.1 ms | Gravel poses: ruts visible, grip unchanged (cars thread owns grip) |
| D7 | Erosion and drainage | Darker damp soil in ditches and culverts from the flow accumulation of the elevation data | 0.1 ms | Ditch frames: damp band along the low line |

Order: D1 and D2 first (cheap, every road), then D5, D4, D6, D7, and D3 last, because it is the only one that costs real frame time.
