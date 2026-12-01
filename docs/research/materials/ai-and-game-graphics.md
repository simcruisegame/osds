# AI and graphics for OSDS: research (30 November 2026)

Scope: better, more innovative graphics and more use of AI, for a UE 5.8 game that builds the US from open data, on a laptop RTX 2070 Max-Q (8 GB), 45+ fps at High 1080p, hardware Lumen at Ultra.

Tags: [V] = read on the page today; [S] = from a search summary, not opened; [K] = from my own prior knowledge, not re-checked today; (estimate) = not measured. Licence notes are not legal advice. Effort: S = days, M = 1-2 weeks, L = more.

Not repeated here (already in the repo): hex-tiled detail kit, the 15-method detail table, corridor relief, unbaked sun, process-true corridor texture, cross-section, NSI facades, the surface knowledge graph, `scripts\realism.ps1` photo-pose score, the REGEN/EPE/DLSS 5 assessment in `docs/research/innovation/hyper-detail-proposals.md`.

---

## 0. Two facts from our own docs that change the ranking

1. **The GPU budget is already blown.** The detail-kit test in `world-detail-methods.md` measured about 48 ms GPU per frame at High 1080p, driver's seat, plugged in and power-capped (that is about 21 fps; the target is 22 ms or less). Every new look feature has to be paid for first. The cheapest source of milliseconds is a good upscaler (section D).
2. **The legal rule is stricter than most "open" models.** The team's rule (hyper-detail-proposals.md section 7) rejects SDXL (LAION training data), Real-ESRGAN (DIV2K), SAM (SA-1B), Moondream and Florence. By that rule, the shipped detail kit and `real-esrgan-general-x4v3.onnx` in `data/ai/` are already out of line. I use two tiers below:
   - **Tier A, clean by construction:** weights trained by us only on CC0 / public-domain / our own data. Safe to ship.
   - **Tier B, weights licence allows commercial output, training data opaque or web-scraped** (SDXL, SD 2.x-based Marigold, FLUX). Fine for dev-time reference or an Owner-approved exception; not clean under the stated rule.

---

## A. How top games get photoreal looks

Honest limit: Playground, Polyphony, Kunos and BeamNG publish little. Most items below are from press coverage and my own knowledge; the searches found no primary talk for FH5, GT7, AC EVO or Unrecord. Treat as pattern, not spec.

| Game | What is known | Source |
|---|---|---|
| Forza Horizon 5 (2021) | Raster GI, no RT lighting; ray tracing only in the car viewer for reflections; a team captured Mexico on site; very high-resolution scanned textures; the series GI is "surfel GI" (Forza Motorsport, same tech), no baked light | [S] TweakTown, TechRadar, GamingBolt (Nov 2021, Oct 2023). Substrate/Adobe biome article exists: https://www.adobe.com/products/substance3d/magazine/forza-horizon-5-crafting-rich-and-diverse-mexican-biomes.html [not opened] |
| Gran Turismo 7 (2022) | No primary source found today. [K] Photographed/scanned track data, HDR display tuning, RT reflections in replays/showcase only | not verified |
| Microsoft Flight Simulator 2024 | ML classification of terrain places materials with blended gradients; ground "dressing" (pebbles, grass) over ground textures; snow and wet gravel simulated; community says the overlay softens base textures; the cost is real (about 10 % fps in one test per our earlier doc) | [S] PC Gamer, TechRadar, forum threads; our `flight-simulator-study.md` |
| Cyberpunk 2077 | Path tracing "Overdrive" (April 2023): 2 bounces chosen as balance; RTXDI for many lights; DLSS 3.5 Ray Reconstruction replaced the hand-made denoiser (4K test 69 to 103 fps, PC Gamer) | [S] NVIDIA, PC Gamer |
| Unrecord (UE5) | Realism credited by viewers to Lumen/RT lighting, a believable camera model and strong motion blur; community post-process recipes list lens distortion, vignette, falloff, sensor artifacts. The developers have not published a breakdown | [S] forum and 80.lv write-ups |
| BeamNG.drive | [K] In-house engine, layered terrain materials with detail + macro textures, dynamic rain wetness, decals for skid marks and damage. Not re-checked | not verified |
| Assetto Corsa EVO (2025, early access) | Proprietary engine (not Unreal); real-world tracks use full PBR with photo-scanned textures, 3D trees and ground vegetation; later updates revised car paint, post-processing, indirect specular, cloud shadows | [S] official site, GTPlanet, Drifted |

### The pattern behind all of them (what we can copy, cheapest first)

| # | Trick | Why it reads as "photo" | Cost for us | Status in OSDS |
|---|---|---|---|---|
| 1 | **Camera model, not "game look"**: filmic/ACES-like tone curve with a shoulder, correct exposure for time of day, local exposure, bloom with real highlight roll-off, slight lens softness at edges, vignette, small chromatic fringe, grain at the ISO a real phone or dash cam would use | The eye identifies "photo" by the camera, before it checks the world | 0.1-0.3 ms (estimate) | Partly: `OSDS.Env.Look` and local exposure CVars exist; no fitted camera |
| 2 | **Wetness system**: darker, smoother, more saturated surfaces when wet; puddles by curvature; wet-line on tyre tracks; rain streaks; wet foliage | Biggest single jump in driving screenshots [K, opinion] | 0.1-0.3 ms; mostly material math | Not in the repo notes found |
| 3 | **Layered / blended terrain materials with height-based blending**, macro variation (one low-frequency tint map) and detail (high-frequency normal) | Hides tiling; gives edges between materials that follow stones, not a soft crossfade | 0.2-0.5 ms | Hex-tiled detail kit and ADR 0006 cover part; no height-blend stated |
| 4 | **Decals** (cracks, patches, oil, skid marks, manhole covers, lane arrows worn) | Breaks the "clean mesh" look, cheap and local | 0.05-0.2 ms (estimate, deferred decals) | corridor texture plan partly covers |
| 5 | **Scanned PBR (CC0 sets from ambientCG, Poly Haven; Fab/Megascans)** | Real micro-detail in albedo and normal | VRAM 270-300 MB for ~64-96 sets (our estimate in detail-engine.md) | Planned |
| 6 | **Lighting**: GI plus a physically based sky (real turbidity, real sun), sky light with correct ground bounce, contact shadows | Correct light colour is more important than more bounces | Lumen already; sky is data | See E3 |
| 7 | **Measured materials** (UE 5.8 Substrate imports X-Rite AxF measured materials [S]) | Real car paint and fabrics; not for terrain | 0 for roads; useful for car paint only | Car team |
| 8 | **Motion blur and temporal stability** | Photo = a shutter, not a snapshot | Budget-neutral | Exists |

Cheap versus expensive: 1, 2, 4, 6 are cheap (under about 0.3 ms each, estimate); 3 and 5 cost VRAM and texture bandwidth; path tracing (Cyberpunk) is not possible on a Turing laptop and is not recommended.

---

## B. AI to make materials, offline

Rule: runs offline on the dev PC or a rented GPU; nothing ships except the output textures (and, if we train it, our own small model).

| Method | What it gives | 8 GB GPU / CPU? | Weights licence | Training data | Tier | Effort | Verdict |
|---|---|---|---|---|---|---|---|
| **MatSynth** (dataset) | 4,069 tileable 4K PBR materials; sources ambientCG, CGBookCase, Poly Haven, ShareTextures, TextureCan are CC0; a limited set by one artist is CC-BY [V HF page] | n/a | Dataset: CC0 + CC-BY (filter the CC-BY set or give credit) | CC0 | A | S | **Use as the base library and as training data for our own model** |
| **Own small image-to-PBR network** (U-Net on MatSynth, learn normal, roughness, height from an albedo photo; relight with random lights to make training pairs) | A tileable PBR stack from any photo of ground, asphalt, wall | Trains on one 8 GB card at 256-512 px crops in days, or a rented GPU for a few dollars (estimate); inference on CPU in seconds | Ours | CC0 | A | M | **Recommended.** This is "Proposal 9" in hyper-detail-proposals.md, made concrete |
| **Marigold IID-Appearance v1.1** (albedo, roughness, metallic from one image) and **IID-Lighting** (albedo, shading, residual); Normals v1.1 | Strong, state-of-the-art intrinsic decomposition | 0.9 B parameters; longer side about 768 px; fits 8 GB in fp16 (estimate); slow but offline | Model card says CreativeML Open RAIL++-M [V]; repo code Apache-2.0 [S] | Fine-tuned from Stable Diffusion 2 (LAION); fine-tune data not stated on the card [V] | B | S | Dev-time reference and A/B only; do not ship its outputs without an Owner decision |
| **StableNormal** | Sharper normals from one image | Likely fits; not verified | Not found today | Not found | B? | S | Skip; Marigold normals or our own network cover it |
| **MatFuse** (text, image, sketch, palette conditioned; 0.4 B) | Fills missing materials; palette control is useful to match a soil colour | fp16 example on CUDA; fits 8 GB (estimate) | MIT [V] | Not stated on the card [V]; paper arXiv 2308.11408 | check | S | Test for gap-filling; read paper for data before shipping |
| **StableMaterials** | 512 px, LCM 4-step, generation from text or image | Fits 8 GB; patched refiner [S] | OpenRAIL per detail-engine.md; not re-verified | MatSynth plus semi-supervised unlabeled images (web) [K] | check | S | Same as MatFuse |
| **Material Palette** (CVPR 2024) | Extracts a PBR material from a region of one photo (concept + LoRA on Stable Diffusion) | Heavier (per-image LoRA training, minutes on a 24 GB GPU) [K] | Repo licence unconfirmed; an aggregator says MIT [S] | Builds on Stable Diffusion (LAION) | B | M | Not recommended: slow per image, opaque base |
| **MaterialPicker** (Adobe, SIGGRAPH 2025) | Material from photo or text, handles skewed photos | Not available or licence unknown [S] | Unknown | Unknown | ? | n/a | Watch only |
| **Material Anything** (CVPR 2025) | Materials for a 3D mesh (not seamless textures) | Heavy | Aggregator says MIT [S] | Unknown | ? | n/a | Not our problem (buildings use a texture kit, not UV-painted meshes) |
| **Substrate 3D Sampler "image to material"** (Adobe) | Photo to PBR in a paid tool | Desktop app | Commercial subscription; outputs usable | Adobe Firefly-style licensed data [K] | A-ish | S | Fine for a handful of hero materials; not for scale or CI |
| **FLUX.2 klein 4B** / **FLUX.1 schnell** (text to image, then derive maps) | Photorealistic top-down textures of any prompt | Blog says 4B needs about 13 GB; the model page says about 8.4 GB; docs say about 8 GB. Quantised (GGUF/FP8) fits 8 GB; offline only [S, sources disagree] | Apache-2.0 for 4B and its autoencoder; 9B is non-commercial [S] | Not disclosed | B | S | Better than SDXL for textures; same tier-B caveat |
| **Classical photo-to-PBR** (Materialize-style: height from luminance via high-pass, normal via Sobel, roughness from local variance) | Quick, deterministic, zero legal risk | CPU | Our code | none | A | S | Use as fallback and baseline for the network above |

**Recommendation B.**
1. Now (S): build the base library from the CC0 portion of MatSynth plus ambientCG/Poly Haven; keep a manifest with licence per file (detail-engine.md already specifies the CI check).
2. Next (M): train our own image-to-PBR U-Net on MatSynth; apply it to photographs we own or CC0, and to NAIP-derived swatches for missing ground classes.
3. Keep Marigold/FLUX as dev-time reference to judge our network; do not ship their output unless the Owner approves tier B.
4. The SDXL detail kit currently in the game is tier B by the team's own rule; plan to replace it with output from step 2.

---

## C. AI reading the real place

Principle: the most valuable "AI" here is not a big model. Most signals are one cheap classifier, or none, plus public-domain data.

| Job | Cheapest sound method | AI option and licence | Effort | Notes |
|---|---|---|---|---|
| **Roof colour** | k-means / median colour of NAIP pixels inside the OSM footprint, after the existing "unbake the sun" step; no AI | none needed | S | Highest gain per effort in this section. NAIP is public domain [K] |
| **Roof material** (shingle, metal, tile, flat membrane, gravel) | Weak labels: OSM `roof:material` tags on NAIP chips, train our own small CNN | Own weights (tier A). OSM is ODbL: attribution, share-alike applies to the database; a model trained on it is arguably a Produced Work, check [K]. Public datasets exist but were not licence-checked: Bonn Roof Material (OSM labels, Maxar via OpenAerialMap) [S], RoofSense (Dutch 8 cm imagery) [S], RoofNet [S] | M | Imagery resolution matters: NAIP 0.6 m is coarse for shingle vs metal. Expect good only for large roofs |
| **Wall material** | OSM `building:material`, NSI construction type, Census era (already planned) | Mapillary photos as development-time statistics only | M | Mapillary imagery is CC-BY-SA [V]; the Vistas research dataset is not free for commercial products [S]; no source says a model trained on CC-BY-SA is not a derivative. Do not train shipped weights on it |
| **Road surface and condition** | OSM `surface=*`, HPMS, lidar intensity | Own CNN on NAIP chips with OSM `surface` as weak label | M | Lidar intensity route already in world-detail-methods.md |
| **Tree crowns and species** | Lidar canopy height model + watershed (already proposed) | DeepForest tree model, MIT, trained on NEON RGB/LiDAR [S]; a 54-genus classifier on NEON imagery, MIT [S]; no NAIP-trained species model was found [S] | M | NAIP 0.6 m limits species; use TreeMap/LANDFIRE for species group |
| **Segmentation, general** | Classical + lidar | **SAM 2**: Apache-2.0 [S]. But it was trained on SA-1B (research licence) and SA-V [K], so it fails the team's own rule (hyper-detail-proposals section 7). **SAM 3** has a custom licence (Nov 2025) with use restrictions and a termination clause [S]. **DINOv3** satellite weights: custom DINOv3 Licence, commercial use allowed, redistribution must carry the licence [S]; pretraining data is large and web-based | S-M | Use SAM 2 or DINOv3 only as dev-time label helpers (to make training labels for our own tiny model), never in shipped weights, unless the Owner relaxes the rule |
| **Depth from a photo** | none | Depth Anything V2 Small is Apache-2.0; Base/Large/Giant are CC-BY-NC [S] | S | Small is acceptable for dev-time use; training data of V2 includes pseudo-labels on web images |
| **Land cover** | NLCD (public domain) | SatlasPretrain weights ODbL-BY [S, unverified]; FLAIR dataset (Etalab open licence, French imagery) [S] | M | We do not need it: NLCD exists for the US |

**The clean trick: weak-label self-training ("eyes from our own map").** OSM already labels millions of buildings and roads with material tags; NAIP imagery is public domain; lidar is public domain. Train a tiny CNN (a few hundred thousand parameters, CPU inference like `scan-eye-student.onnx`) to predict those tags from the imagery, then use it where the tags are missing. Weights are ours, the training data is open, so it passes the team rule. Check the ODbL position once, then keep the model small and per-region. No game or MSFS-style pipeline I could find ships this; it is how Blackshark-style classification can be made in the open.

**Recommendation C.** Do roof colour (classical, S) this week; train the OSM-weak-label eye for roof material and road surface (M); leave tree species to TreeMap plus lidar shape; keep SAM 2 and DINOv3 as dev-time label tools only.

---

## D. AI and tech at runtime that fits the budget

### D1. Upscaling (the one runtime AI that pays for itself)

| Option | On RTX 2070 Max-Q | Cost | Licence | Verdict |
|---|---|---|---|---|
| **DLSS Super Resolution, CNN models** (DLSS 2/3.x era) | Yes, Turing supported | Small tensor cost; typically 1-2 ms at 1080p output (estimate, not measured) | NVIDIA RTX SDKs licence; plugin for UE 5.7 downloadable (DLSS 4.5 plugin 8.6.1, 21 May 2026) [S]; the plugin is not on the NVIDIA page for 5.8 as far as I could verify; a forum post mentions a 5.8 build (v8.7.2) [S, unverified] | **Do first** |
| **DLSS 4 / 4.5 Transformer SR** | Runs on all RTX; Turing and Ampere tensor cores lack FP8 so the penalty is real; Digital Foundry (via Notebookcheck) says the 2nd-gen model's cost "can easily offset the modest visual quality uptick" on RTX 20/30; one RTX 2060 laptop report: 87 to 69 fps in Cyberpunk [S] | Measure: preset K (gen-1 transformer) versus CNN on our scene | Same | Offer as a quality option; default to the cheaper preset after measuring |
| **DLSS Ray Reconstruction** | Possible but heavy on Turing; analysts advise CNN or off [S] | High | Same | Skip on this laptop |
| **DLSS Frame Generation / Multi Frame Gen** | Not available on Turing (RTX 40 / 50 only) [S] | n/a | n/a | No |
| **DLSS 5 neural rendering** | Partner-only, no public SDK, no evaluation licence, as of the NVIDIA staff post of 9 and 20 Nov 2026 [V]; RTX 50 only per our earlier doc | n/a | Terms unpublished [V] | Not available to us. Remove from plans until public |
| **XeSS 2 Super Resolution** (DP4a path) | Should run on Turing [inference, not verified]; XMX paths need Intel Arc | Higher than DLSS on non-Intel (estimate) | SDK is on GitHub as pre-compiled binaries; not open source, no modification rights [S] | Fallback for non-NVIDIA players |
| **UE Temporal Super Resolution (TSR)** | Yes, built in | About 1-2 ms at 1080p (estimate) | Epic EULA | The baseline we already use; lower the screen percentage |
| **FSR 3.x SR** | Yes | Low | MIT for the 3.1 source per your query; I did not verify | Cheap fallback; check the licence file |

**Why this is first:** at 67 % scale per axis (DLSS "Quality"), pixel work falls to about 45 % of native; if the frame is pixel-bound (Lumen, shading, shadows are), the saving is plausibly 25-40 % of GPU time (estimate). That covers the 48 ms to 22 ms gap only partly; Lumen cost also has to come down (D3).

DLSS licence note: NVIDIA's terms usually require an attribution line or trademark notice [K, not verified]; the project rule is "no brand logos or badges". Read the RTX SDKs licence (Jan 2023 PDF and the current plugin terms) and decide whether a text credit is allowed.

### D2. Neural texture compression (RTX NTC)

Status: SDK v0.10.0 beta; NVIDIA blog lists Turing and newer with driver 570+; the DX12 path relies on a preview Agility SDK and Shader Model 6.10 linear algebra needs a pre-release driver (620.12+) [S]. Licence: NVIDIA RTX SDKs licence; beta builds carry no production guarantee [S]. Not integrated in UE. Gain: large VRAM saving on dense material stacks; our planned library is only about 300 MB, so we do not need it. Effort L. **Skip now; revisit when stable and in UE.**

### D3. Denoising and GI on Turing

- **Lumen HWRT** in 5.7 got a performance push; Epic wants HWRT to be the default and is deprecating the software detail-trace path [S]. Epic's guide says HWRT is "quite sensitive to large amounts of instance overlaps" and rebuilds the TLAS each frame [S]. No RTX 2070 numbers were found; measure.
- **UE 5.8** (released June 2026 [S]): **Lumen Lite** (beta, medium-quality GI using Lumen-compatible irradiance fields with probe occlusion), **MegaLights** now production ready, mesh-based terrain, Substrate AxF import [S]. **Lumen Lite is the obvious candidate for the High tier on this laptop**, keeping hardware Lumen for Ultra. Effort S-M (a console variable plus a look comparison with the realism score).
- Neural denoisers for Lumen (DLSS RR, NRD): not recommended on Turing (see D1). Lumen's own temporal denoiser stays.

### D4. AI-fitted colour look per place (runtime part is a LUT)

- The runtime cost is one 3D LUT lookup (about 0.05 ms, estimate).
- **Fit offline, not per frame.** Learned adaptive LUT networks exist (Image-Adaptive 3D LUT, TPAMI; "<2 ms for 4K" on a desktop GPU [S]; SepLUT code is Apache-2.0 [S]; the original repo licence was not shown), but they are trained on photo-retouching data (MIT-Adobe FiveK etc.), which is not clean. Our approach needs no net: optimise a 33^3 LUT plus 4-6 camera parameters so that render statistics match the statistics of licensed photographs (Reinhard 2001 / Pitié 2007 colour transfer, [K]). Photographs are used only at dev time; only the LUT ships.

### D5. Full-frame photorealism enhancement (EPE, REGEN, HyPER-GAN)

- REGEN: 33.5 ms at 960x512 on an RTX 4090 per our earlier doc; the 2026 HyPER-GAN comparison says REGEN gets 11 fps at 1080p on a 4090 and nothing existing reaches 30 fps at 1080p [S]. HyPER-GAN claims 6x faster than lightweight paired methods at 1080p, hardware not stated in the abstract, temporal consistency "maintained" with no number [V abstract]. Trained on paired renders and photorealism-enhanced output plus unpaired real patches.
- On an RTX 2070 Max-Q this is far outside a 22 ms budget. Training data issues stay (Cityscapes-style targets).
- **Verdict: not now.** Re-check if a model with clean data is shown at under 4 ms on Turing.

---

## E. Ideas nobody ships, grounded in what OSDS already has

Not claimed as world firsts: "no shipping product found by search" only.

### E1. Material knowledge base driving layered materials (extend `surface-rules.json`)

OSDS already has the place graph, the surface graph prototype and a CC0 library plan. Add measured inputs to the same rules:
- Soil colour from NRCS soil survey Munsell colour; rock family from the USGS geologic map (public domain; already in Proposal 2).
- A **material card** per surface class holding physical ranges: albedo range, roughness range wet and dry, porosity (how much it darkens when wet), specular F0, dust/moss/lichen susceptibility. The shader reads the card plus wetness, age and exposure.
- Effort M; GPU about 0 beyond the materials. **Gain: high** and fits ADR 0006 (detail in shading).

### E2. Weathering from climate data ("age = exposure")

Per tile, compute a few public-domain exposure scalars once on the CPU and cache them with the scan:
- UV bleaching: annual solar radiation by facing (NREL NSRDB; public domain) [K].
- Rain streaking and moss: annual precipitation and humidity (PRISM or NOAA normals) × facing and shade [K].
- Frost cracking: freeze-thaw cycle count from NOAA normals [K]; salt wear: snow days (also in Proposal 6).
- Pavement age: HPMS year of last improvement where available.
Feed them as per-tile masks into the existing layered material (soot, bleach, streak, moss, cracks). Effort M. This makes Phoenix, Seattle and Maine look different with the same kit. I found no driving game that drives weathering from a climate dataset [S: no hit; not proof].

### E3. Per-place sky and haze from real atmosphere data

Set aerosol (haze) and sun colour per place and date from open reanalysis (NASA MERRA-2 aerosol optical depth [K, licence open]; Copernicus CAMS under CC BY 4.0 [K, verify]) plus live weather already used. Gives the smoky West, the humid Southeast haze and clear mountain air at zero GPU cost. Check cloud and exposure with Poly Haven CC0 HDRIs as ground truth for sun and sky colour. Effort S-M.

### E4. AI "realism critic", extended and closed in a loop

`scripts\realism.ps1` and `lab\realism\score.py` already score frames at the pose of a licensed photograph (layout, tone, colour, structure, detail, sky) and write `history.csv`. Next steps:
1. **Auto art director**: Bayesian or CMA-ES optimisation over about 20 look parameters (exposure, contrast, saturation by hue, LUT strength, bloom, grain, sky turbidity) per cluster of (Köppen × land cover × season × time of day), maximising the score on held-out poses. Runs offline overnight; outputs go to a table (E5). Effort M.
2. **Clean learned critic** only if needed: FLIP (BSD-3 [K]) plus spectrum-slope and colour-distribution statistics need no weights. A learned perceptual model (CLIP, DINO) is a dev-time number, not shipped, and is tier B.
3. Important guard: current scores are 35-46 / 100 and the layers barely move them (detail kit table: lummus 45.8 vs 45.8). A metric that cannot see the change cannot steer it; add near poses (1.2-2 m) where the detail layers act.

### E5. Per-place colour science table

Combine D4 and E4: about 200 LUT + camera parameter sets keyed by place cluster, blended as the car moves; about 30 MB (estimate in the existing doc). Same as hyper-detail Proposal 10, but with the optimiser from E4 doing the fitting rather than a one-shot transfer. Guard: the table must not alter albedo choices, only camera-like changes.

### E6. Own-weights "eyes" trained on OSM weak labels (see C)

The distinctive part: a self-bootstrapping pipeline in which OSM labels teach a small CPU model what roofs, surfaces and walls look like in NAIP, then fill the places OSM left blank. The result stays clean by construction. Effort M.

### E7. Sun-true local shading cues from lidar (already prototyped)

Keep "unbake the sun" and corridor relief as the base; add the **sky-view factor** and the E2 masks to the same per-tile texture so occlusion, wear and wetness collect in the right places (curb lines, culverts).

---

## F. Ranking: the six highest-impact moves (visible gain per effort)

| Rank | Move | Gain | Effort | Runtime cost | Licence status |
|---|---|---|---|---|---|
| 1 | Upscaler tier: DLSS SR (CNN or Transformer preset, measured) with TSR and XeSS/FSR fallback; plus Lumen Lite at High | Pays for every other item; 25-40 % GPU saving (estimate) | S | Saves, not spends; DLSS about 1-2 ms (estimate) | NVIDIA RTX SDKs licence for DLSS (check attribution rule); XeSS binary licence; TSR/Lumen Lite are Epic. DLSS 5 not available |
| 2 | Camera pipeline and per-place look: filmic curve, lens, grain, halation, fitted LUT; plus E3 haze | High, global | S-M | 0.1-0.3 ms (estimate) | Clean: our code; photographs used for statistics only, never shipped |
| 3 | Wetness and climate weathering (E1, E2) on the layered materials | High, in every frame | M | 0.1-0.3 ms (estimate) | Clean: US public-domain climate and soil data, OSM ODbL for tags |
| 4 | "AI reads the place" with no big model: roof colour from NAIP now; OSM-weak-label small CNN for roof and road material | Medium-high | S then M | 0 at run time (CPU, cached) | Clean: our weights, public-domain imagery; verify ODbL Produced-Work position once |
| 5 | Clean material generator: MatSynth CC0 library plus our own image-to-PBR network replacing the SDXL kit | Medium, removes a legal risk | M | 0; VRAM about 300 MB for the library | Clean (tier A). Marigold, FLUX, SAM, DINOv3 stay tier B or dev-time only |
| 6 | Auto art director: optimise look parameters per place against the realism score (E4) | Medium-high, compounds #2 | M | 0 at run time | Clean; learned critic only at dev time |

Also high value and cheap (Owner playtest, section H): run the grass field on embankment and cut-slope materials and add 0-15 m blade geometry; the flat bank is most likely a coverage and silhouette gap, not a missing AI.

Not recommended now: full-frame AI repaint (REGEN, HyPER-GAN, EPE), DLSS 5, DLSS Ray Reconstruction on Turing, RTX Neural Texture Compression, SAM 3 or Material Palette in the shipped path.

## G. Open items to resolve before shipping

1. Read the current NVIDIA RTX SDKs / DLSS plugin licence: attribution wording versus "no brand logos or badges". [check]
2. Owner decision on the training-data rule: strict (tier A only) or "weights licence allows commercial output" (tier B allowed). It decides Marigold, FLUX, SAM 2 and the existing SDXL kit and Real-ESRGAN.
3. Whether a model trained on ODbL-labelled data is a Produced Work and what that requires. [check]
4. Measure on the target laptop: DLSS CNN vs Transformer K at 1080p, Lumen HWRT vs Lumen Lite at High. All GPU numbers above are estimates.
5. Marigold IID-Appearance training data: the card does not say; the paper does. [check]
6. Hypersim and VKITTI licences if we rely on any model that was fine-tuned on them. [check]

## Sources

- Material Palette (CVPR 2024): https://arxiv.org/abs/2311.17060 ; project: https://astra-vision.github.io/MaterialPalette [S]
- Marigold IID-Appearance v1.1 card: https://huggingface.co/prs-eth/marigold-iid-appearance-v1-1 [V]; Marigold repo: https://github.com/prs-eth/marigold [S]
- MatSynth: https://huggingface.co/datasets/gvecchio/MatSynth [V]
- MatFuse: https://huggingface.co/gvecchio/MatFuse [V]
- StableMaterials: https://arxiv.org/html/2406.09293v3 [S]; MaterialPicker: https://arxiv.org/html/2412.03225v3 [S]; Material Anything: https://arxiv.org/html/2411.15138v1 [S]
- FLUX.2 klein 4B: https://huggingface.co/black-forest-labs/FLUX.2-klein-4B and https://bfl.ai/blog/flux2-klein-towards-interactive-visual-intelligence [S]
- DLSS 4.5 analysis (Notebookcheck): https://www.notebookcheck.net/DLSS-4-5-image-quality-and-performance-analysis-2nd-gen-Transformer-brings-improved-visual-fidelity-with-hidden-performance-penalty.1194908.0.html [V]
- DLSS 4 on all RTX, frame gen excluded: https://wccftech.com/nvidia-dlss-transformer-model-takes-over-cnn-all-geforce-rtx-gpus-improved-visual-quality/ [S]
- DLSS UE plugin archive: https://forums.developer.nvidia.com/t/nvidia-dlss-unreal-engine-plugin-archive/377564 [S]
- DLSS 5 plugin not public (NVIDIA staff, Nov 2026): https://forums.developer.nvidia.com/t/official-dlss-5-neural-rendering-plugin-access-for-unreal-engine-5-8-2/382731 [V]
- XeSS 2 SDK: https://github.com/intel/xess ; Tom's Hardware release note [S]
- RTX Neural Texture Compression: https://github.com/NVIDIA-RTX/RTXNTC ; blog https://developer.nvidia.com/blog/get-started-with-neural-rendering-using-nvidia-rtx-kit/ [S]
- UE 5.8 release notes: https://dev.epicgames.com/documentation/unreal-engine/unreal-engine-5-8-release-notes [S]; Lumen performance guide: https://dev.epicgames.com/documentation/unreal-engine/lumen-performance-guide-for-unreal-engine [S]
- HyPER-GAN: https://arxiv.org/abs/2603.10604 [V abstract]; REGEN: https://arxiv.org/abs/2508.17061 [S]
- SAM 2 / SAM 3 licences (Roboflow summaries): https://roboflow.com/model-licenses/segment-anything-2 , https://roboflow.com/model-licenses/segment-anything-3 [S]
- DINOv3 licence: https://ai.meta.com/resources/models-and-libraries/dinov3-license [S]; Depth Anything V2: https://github.com/DepthAnything/Depth-Anything-V2 [S]
- DeepForest: https://huggingface.co/weecology/deepforest-tree ; genus model https://huggingface.co/weecology/cropmodel-tree-genus [S]
- Roof material datasets: https://arxiv.org/html/2505.19358v1 (RoofNet), https://figshare.com/articles/dataset/Bonn_Roof_Material_Aerial_Imagery_Dataset/28713194 (Bonn), ISPRS RoofSense [S]
- Mapillary CC-BY-SA: https://help.mapillary.com/hc/en-us/articles/115001770409-CC-BY-SA-license-for-open-data [V in earlier doc, S today]
- Image-adaptive 3D LUT: https://arxiv.org/abs/2009.14468 ; SepLUT: https://github.com/ImCharlesY/SepLUT [S]
- Forza Horizon 5 / Motorsport coverage: https://www.techradar.com/ (RT usage), https://gamingbolt.com/ [S]; MSFS 2024: https://pcgamer.com/games/sim/more-details-on-ms-flight-simulator-2024-including-full-3d-landscapes-in-30-biomes [S]; Cyberpunk Overdrive: https://www.nvidia.com/en-au/geforce/news/cyberpunk-2077-ray-tracing-overdrive-mode-interview/ [S]; Unrecord: https://80.lv/articles/tutorial-setting-up-an-unrecord-style-bodycam-effect-in-ue5 [S]; AC EVO: https://assettocorsa.gg/assetto-corsa-evo/ [S]

---

## H. Owner playtest question: roadside bank grass looks flat (no blades, no texture)

Added 30 November 2026 at the Coordinator's request. I did not look at the Owner's frame or the shader code; the diagnosis below is a hypothesis from our own docs and must be checked with a captured frame.

### H1. What we already have (so the fix is probably coverage and silhouette, not a new technique)

`world-detail-methods.md` (13 November) shipped a three-scale "grass field" in the ground shader: hex-tiled photograph, clump/patch noise, and an in-pixel shell march (8 shells, 8 cm to ground, one tapering blade per 2 cm cell) only **under 22 m**, faded out **where the land-cover mask is under about 0.6**. Measured +1.0 ms at High (the doc says about a third of that at full power). The doc itself says "It is subtle; the clump and patch sizes do more for the lawn than the blades". The field was written for tile ground and then the regional landscape.

Likely reasons a **roadside bank** still looks flat (verify in this order):
1. The bank is a different mesh or material (road embankment or cut slope from the cross-section work, or a steep landscape triangle) that does not run the grass field, or runs it with the land-cover mask under 0.6 on the verge.
2. UV stretch on steep slopes (the Bixby note in hyper-detail-proposals: triplanar needed above about 30 degrees).
3. Past 22 m there is only the hex photograph plus noise: no blade shapes.
4. Shell blades live inside the pixel, so no blade ever breaks the bank's outline. This is the one thing shading cannot fix (the "outlines are geometry" rule in hyper-detail-proposals section 2).

### H2. How games make near-road grass convincing cheaply

| Technique | What it gives | Cost | Source | Fit for OSDS |
|---|---|---|---|---|
| **GPU-instanced blade geometry with hard distance culling** (V-shaped or single-quad blades; widen blades and draw fewer with distance; bend by height; stretch blades that face the camera edge-on) | Real silhouettes and parallax | The Ghost of Tsushima talk (Sucker Punch, GDC) is the reference; one independent write-up quotes about 83,000 blades on screen at about 2.5 ms, which I could not check against the talk [S] | Ghost of Tsushima; Unity and Godot re-implementations exist [S] | **Best match for the silhouette gap.** Only within about 15 m of the road edge and only on verge classes. Budget 0.3-0.5 ms (estimate) |
| **UE Nanite foliage / PCG static-mesh grass** | Real meshes, UE-native | Forum reports for 5.7: Nanite instances ignore normal cull-distance settings; one user reports PCG cull distance broken in 5.8; Epic says Nanite foliage settings may change [S, anecdotes] | Epic docs, forum threads | Risky on 5.8; test first. Non-Nanite grass with explicit cull distance is the safer path |
| **Shell texturing** | Volumetric look from above, no geometry | We already do it in-pixel (+1 ms High) | our `FGF` field | Keep; extend coverage to banks |
| **Clump cards** (5-30 blades per card, a few variants, alpha-tested or Nanite) | Real blade colour and tips with far fewer instances | Overdraw cost, about 0.2-0.5 ms (estimate) | Standard in open worlds [K] | Use between the blade zone and about 60 m instead of a flat photograph. CC0 sources: Poly Haven, ambientCG; Megascans on Fab is UE-only [K] |
| **Wind** | Movement hides repetition and sells "alive" | One scrolling gust texture sampled in the vertex shader, a few ALU [K] | Almost every open world | Drive it from live wind speed and direction (the weather layer has them) |
| **Blade colour taken from the ground under it** | No "stuck-on" look | about 0 | Ghost of Tsushima and others [S] | Use NAIP-derived or soil colour plus `GrassDry` |
| **Visible soil and thatch between blades** | Density is read from the gaps | 0 | standard | Partly there; add SSURGO soil colour (Proposal 2) |

**Recipe for the bank (S to M):**
1. Run the grass field on the **embankment, cut-slope and verge materials**, and count the verge as grass even where the land-cover mask is under 0.6 (use distance to the road edge as a second mask). S.
2. **Triplanar** the bank above about 30 degrees. S.
3. **Real blade geometry** for the 0-15 m verge strip only, GPU-instanced, 2-3 variants, widening with distance, fading into the shell field; dry and tan variants from `GrassDry`. M. 0.3-0.5 ms (estimate), paid for by the upscaler (section D).
4. **Clump cards** for 15-60 m. M.
5. **Wind** from the weather layer. S.
6. Add a **near realism pose** at 1.5-3 m. The present poses are 10 m or more away, where the field cannot move the score, so the metric will stay blind to this fix until a near pose exists.

### H3. Could an "AI video overlay" (per-frame AI repaint) fix it on an RTX 2070 Max-Q?

**No, not on this hardware, and not for this problem.**

| Question | Honest answer |
|---|---|
| Cost | REGEN, the best published real-time enhancer, needs 33.5 ms at 960 x 512 on an RTX 4090 and 11.5 GB of memory (earlier doc, [V] there). A 2026 comparison says REGEN reaches 11 fps at 1080p on a 4090 and that nothing existing reaches 30 fps at 1080p [S]. A 2070 Max-Q is several times slower (our earlier estimate: 100-250 ms per frame), and our whole frame already costs about 48 ms. HyPER-GAN (2026) claims 6x faster than lightweight paired methods at 1080p but names no GPU and gives no stability number [V abstract]. RTR-DiT (2026, autoregressive few-step video diffusion) claims "real time" with no latency, GPU or size in the abstract [V]. A game style-transfer paper (PQDAST) reports 5-10 fps in its in-engine tests, GPU not named [S]. |
| Flicker and temporal stability | The literature says per-frame stylisation flickers and that networks amplify small input instability into visible flicker [S]. Grass is the worst case: thousands of thin, high-frequency strands at 100 km/h; an image-to-image network invents different blades each frame. REGEN and EPE publish no stability measure (earlier doc). A KV-cache video model (RTR-DiT) aims at consistency but is far heavier. |
| It does not add what is missing | The repaint paints texture over whatever pixels it is given. It cannot create blade silhouettes the geometry lacks, can look different between frames and machines, and hides wrong data. |
| Licences | REGEN/EPE targets use Cityscapes (non-commercial terms) and GTA V frames (earlier doc). HyPER-GAN's data is "photorealism-enhanced" renders plus real patches, source not named in the abstract [V]. Video-diffusion models carry web-scale training data (tier B). Mapillary imagery is CC-BY-SA and Vistas needs a commercial licence [S]. DLSS 5 neural rendering is partner-only, with no public SDK or evaluation licence as of 20 November 2026 [V]. None is clean to ship. |
| What works instead | Use AI **offline**: fit the shader's numbers (blade height, density, colour, wind amplitude) per species and season by comparing renders with licensed photographs (the optimiser already named in world-detail-methods.md, "Where AI helps (a)"). The frame stays deterministic and stable. |

**Verdict:** not an option for the 2070 Max-Q. Revisit only if a clean-licence model shows temporal stability and under 4 ms at 1080p on Turing. For the bank use the recipe in H2.

### H4. Sources for this section
- Ghost of Tsushima procedural grass: https://gdcvault.com/play/1027214/contactUs ; https://hashnode.com/posts/what-we-can-learn-from-grass-in-ghost-of-tsushima-renders/69e130b2ffbb787634eb9ef4 ; https://github.com/2Retr0/GodotGrass ; https://cainrademan.github.io/Unity-Grass/ [S]
- Nanite foliage: https://dev.epicgames.com/documentation/unreal-engine/nanite-foliage ; https://forums.unrealengine.com/t/ue5-7-nanite-foliage-character-interaction-support-and-future-direction/2698270 [S]
- Flicker and in-game stylisation timings: https://arxiv.org/pdf/2502.16996 [S]; RTR-DiT https://arxiv.org/abs/2604.13509 [V abstract]; HyPER-GAN https://arxiv.org/abs/2603.10604 [V abstract]
- Ours: `docs/research/world-detail-methods.md` (grass field, shells, measurements)
