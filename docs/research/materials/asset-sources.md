# OSDS asset sources: ranked catalogue (research dated 30 Nov 2026)

Not legal advice. Items marked [UNVERIFIED] were not confirmed at the primary source (several Epic pages returned HTTP 403 to automated fetch). Repo not edited.

Columns used per source: what we need from it / licence / allowed? (game build, public repo, modify, UE) / attribution / auto-fetch / priority.

## Ranked catalogue

### 1. Poly Haven (CC0) - PRIORITY 1, commit to repo
- Has: 873 textures (asphalt x20, road x36, brick x108, concrete x80, plaster, roofing, cobblestone, gravel), 522 models, 1000 HDRIs.
- US-useful models (confirmed by API listing): `concrete_road_barrier`, `concrete_road_barrier_02` (Jersey-style), `fire_hydrant`, `street_lamp_01/02`, `utility_box_01/02`, `modular_electricity_poles`, `modular_chainlink_fence`, `modular_street_seating`, `water_manhole_cover`, `metal_trash_can`, `power_box_01`, `grass_bermuda_01`, `grass_medium_01/02`, `shrub_01..04`, `pine_tree_01`, `fir_tree_01`, `jacaranda_tree`, `island_tree_01..03`, `dead_tree_trunk`, rock sets, `modular_urban_apartments_facade`, `modular_fire_escape`.
- Licence: CC0 1.0 (https://polyhaven.com/license). Game build yes, public repo yes, modify yes, UE yes.
- Attribution: none for downloaded assets. Credit is optional (already in Credits.txt). Only if the game calls the live API at runtime: "Powered by Poly Haven" credit (API ToS 2.5). Site text, logos, render previews are NOT CC0.
- Fetch: `https://api.polyhaven.com/assets?t=textures|models|hdris`, `/files/{id}` returns direct `dl.polyhaven.org` URLs with md5 (tested, no key). ToS 2.4: send a unique User-Agent naming OSDS. Scraping the website is forbidden; use the API.
- Traps: do not mirror in bulk without the User-Agent; not a "Bulk Snapshot" deal unless funded (optional).

### 2. ambientCG (CC0) - PRIORITY 1, commit to repo
- Has: 2047 materials, 127 decals, 61 atlases, 440 HDRIs, 2943 total assets in v2 API. Bricks 146, Asphalt 79, Concrete 67, Road 51, Gravel 66, Ground 169, Plaster 35, Tiles 222, Metal 215, RoofingTiles 31, Fabric 107.
- Licence: CC0 1.0 (https://docs.ambientcg.com/license/). All four rights yes. Attribution optional.
- Fetch: `https://ambientcg.com/api/v2/full_json?type=Material&q=Bricks&limit=100&include=downloadData`; zip `https://ambientcg.com/get?file=Bricks077_1K-JPG.zip` (HTTP 302, works). Asset page shorthand `https://ambientcg.com/a/<id>`.
- **Issue #160 finding:** `Bricks076` does NOT exist on ambientCG (API returns numberOfResults 0 for both `Bricks076` and lowercase). `Bricks077` exists. Pick another ID (e.g. Bricks075 or Bricks078 if they exist; query `q=Bricks&sort=Alphabet` to list). Add a build-time validator that checks every `ambientcg:` ID in `lab/surface-graph/surface-rules.json` against the API. Current refs: Plaster001, Plaster003, Ground037, Grass001, Grass004, Bricks077.
- Also valuable: Decal type (road markings, manholes, cracks), Atlas type, Road00x asphalt/road sets.

### 3. CARLA content (CC BY 4.0) - PRIORITY 1 for expanding what we already fetch
- Repo: bitbucket.org/carla-simulator/carla-content, branch ue5-dev; local mirror `D:\sc\carla-content` has LICENSE + Static/ only (43,422 .uasset in tree).
- Licence: `LICENSE` in the content repo is CC BY 4.0 (confirmed in local copy). CARLA GitHub README: code MIT, "CARLA specific assets" CC-BY. Game build yes, modify yes (indicate changes), UE yes. Public repo: legally yes under CC-BY, but files are UE-cooked LFS .uassets of several GB, so fetch at build (current approach, keep).
- Attribution: required. Credit CARLA Team / CVC + link + licence + "changes made" (licenses/CARLA.txt already does this; list every new folder used).
- Traps: (a) the CC-BY blanket covers CARLA-made assets; content repo has some legacy/third-party-looking items [UNVERIFIED provenance], e.g. Static/Town_C with hotel LOGO materials (MI_RuiLiHotel_LOGO), Shanghai auto-show buildings, Banner/Billboard/FoodCart decal ads, vehicle badges. Rule: no brand logos, so exclude these. (b) Pedestrians and vehicles: keep out (badges, likeness, trademarks). (c) CARLA 0.10 blog gives no content licence statement; rely on the repo LICENSE file. (d) CARLA 1.0 now on UE 5.8 (GitHub release 1.0); check if content branch moved.
- Folder counts of .uasset by area in ue5-dev tree (from `git ls-tree`):
  - Used now (fetch-carla.ps1 GameFolders): TrafficSign, TrafficLight, Signs, StreetLight, Pole, GenericMaterials/Facade, Building/Props, Building/Roofs, Vegetation/{Grass,Bushes,PlantsAndFlowers,00_LegacyAssets/Bushes,Leaves}, FX/Decals/{Road,Pavement,GroundDeformation,LargeDecalsMaterials}.
  - **Not fetched, high value:**
    - `Static/Vegetation/Trees` (122 files; Acer saccharum (sugar maple), Pine02, Cypress02, date palm, small tree) and `Vegetation/00_LegacyAssets/Trees` (195 names in candidates.txt). Issue #160: script skips them (and FX and Car folders beyond decals; it lists Vegetation subfolders explicitly, so Trees, Unique, Base and the rest of 00_LegacyAssets are missed).
    - `Static/GuardRail` (285 files: SM_Guardrail, EndL/EndR, Guardrail_UAB, GuardRailPost, SecFence, water drums). Check profile is W-beam vs European; UAB variant may be CARLA's own.
    - `Static/Dynamic/Construction` (68) and `Dynamic/00_LegacyAssets/Construction`: cones, concrete barriers (SM_ConcreteFence), road blockers, warning signs, portable restroom, scaffolding, debris container.
    - `Static/Dynamic/00_LegacyAssets/Trash` (dumpsters, bins, recycling, barrels), `Garden` (BBQ, trampoline, pergola, chairs), `PedestrianProps`.
    - `Static/Building` (Buildings 1947, Houses 776, SpecialBuildings 314: church, farm, silo, windmill, gas station with car wash/canopy/dispenser, garage; BackgroundBuildings 79; Pieces/Windows, Pieces/GroundFloor).
    - `Static/Fence` (233: chain-link/wired, green fence, basket fence, tarp fences), `Static/Wall` (156), `Static/Rock` (45), `Static/Bridge` (66).
    - `Static/Road`, `Static/RoadLine` (lane markings by town, Town10HD set), `Static/SideWalk` (2335 incl. Curbs 30, Gutters 31), `Static/Ground`, `Static/Terrain` (Town11/13 huge, skip).
    - `GenericMaterials/Ground` (grass, dirt, LargeLandscape highway/interurban/mountain/rural), `GenericMaterials/Sidewalk` (25+ instances), `GenericMaterials/00_Functions` and `000_Masters` (needed for materials to load).
    - `Static/Pole/00_IndividualComponents` (ElectricPole01 A-E, AddPole, SolarPost, ReflectivePost, BP_SplinePoweLine = utility poles and spline power line).
    - `Static/FX/Particles`, `Static/Car` raw (Mini only used; Audi TT; other vehicles are trademark risk).
- Fetch: existing script (sparse git + LFS smudge). Add folders to `$GameFolders`; then re-run `scripts/carla-catalog.py` with new RULES (guardrail, cone, barrier, trees, pole kinds). Many assets depend on master materials in GenericMaterials/000_Masters and 00_Functions: fetch those or models load without materials (the existing Saved/CarlaAssets.txt completeness check handles this).

### 4. Quixel Megascans / Megaplants via Fab - PRIORITY 2, fetch locally, do NOT commit
- Status change: on 5-6 Nov 2026 Epic made the **entire Megascans library free** on Fab "for good" (CG Channel, 80.lv, Digital Production, 6-13 Nov 2026; Fab listings updating through 12 Nov). >23,000 assets (scans, surfaces, decals, static vegetation); Megaplants (procedural PVE plants, UE 5.7+, Experimental). Terms updated to allow AI training.
- Licence: Fab Standard License (https://www.fab.com/eula): commercial use, modification, commercially distributing Projects containing the asset, any compatible tool (not UE only), no credit required. Forbidden: "resell or redistribute the asset for free on a standalone basis". Sharing with collaborators allowed "directly, through a private repository, or within the Project itself".
- Public GitHub repo: NO (treat as forbidden). Public repo = redistribution on a standalone basis; the EULA names only private repos. Epic has not answered (forum thread 2665655 has no Epic reply) [UNVERIFIED either way]. Cooked assets inside the shipped installer are fine ("Project").
- Runtime-generated worlds: fine, the game is a Project and instances placed at runtime are part of it. Exposing the raw source textures/meshes extractable from the free installer is the residual risk: ship cooked/packed .pak, not loose source maps.
- Legacy: assets acquired under Unreal Unlimited and not re-downloaded stay "UE-only Content EULA" (Epic support). Download via Fab for Standard terms.
- Attribution: none required.
- Fetch automatically: no public API found. Fab in Epic Launcher (Windows/macOS) or Fab web "Add to library"; Quixel Bridge for legacy. Cannot be scripted in CI legally/robustly. Contributor flow: claim in Fab, place under git-ignored `Content/ThirdParty/Megascans/`; build machine needs a manual step.
- Gaps: Megaplants species are mostly European (Norway maple, beech, oak, spruce, heather); only Huckleberry Oak and Greasewood seen as North American [UNVERIFIED full list]. Static Megascans vegetation has more US species (check listings).
- Trap: do not store Megascans-derived data in `data/art/` committed to the repo (converted/resized copies are still redistribution).

### 5. Epic sample content (City Sample 5.8, Electric Dreams, Matrix Awakens, Rural Australia, Lyra) - PRIORITY 3, local only
- Licence: Epic Content License Agreement (https://www.unrealengine.com/eula/content, 403 to fetch): non-exclusive private use licence; samples designated "Unreal Engine only" may be used in UE projects; restrictions on standalone sale/transfer; cannot be combined under incompatible licences (GPL, CC-BY-SA named). Forum guidance (non-Epic-official): UE sample content may be used in commercial UE games, not outside the engine or resold [UNVERIFIED per sample]. Some are now on Fab under Standard License.
- Public repo: NO. Cooked in installer: yes (UE only, fine for us). Attribution: none known.
- Useful: City Sample (US-like downtown buildings kit, road furniture, traffic lights, 5.8 PCG building graphs), Electric Dreams (forest/vegetation PCG, American-ish temperate forest and rocks), Rural Australia (outback roads, eucalypts: poor US match, useful only for arid ground), Matrix Awakens (same city kit). Low match for US vegetation; best for building kits and street props.
- Fetch: manual via Epic Launcher/Fab. No licence-clean automation.

### 6. Sketchfab CC0 / CC-BY - PRIORITY 2 for props and cars, fetch at build
- Licence per model (CC0, CC-BY, CC-BY-SA, NC). Use only CC0 and CC-BY. CC-BY-SA is a trap (Credits.txt already carries two SA items: share-alike spreads to adapted textures/model; keep isolated). NC is not allowed.
- Public repo: CC0/CC-BY yes (with attribution). Traffic models already fetched with `authoring/cars/sketchfab.mjs`.
- Attribution: author + link + licence + changes for CC-BY (as in licenses/Traffic models.txt). Sketchfab Download API terms require displaying the CC licence and author attribution for each downloaded model; downloads need a signed-in user token (OAuth/API token) so CI needs an owner token kept out of the repo.
- Fetch: Data API v3 `https://api.sketchfab.com/v3/search?type=models&downloadable=true&license=cc0` [parameter names UNVERIFIED], `GET /v3/models/{uid}/download` with token returns glTF zip.
- Traps: trademark brands on cars/props; user-uploaded "CC0" rips of commercial models (verify author is original). 

### 7. Kenney, Quaternius - PRIORITY 3 (low realism, good filler)
- Kenney: all game assets CC0, no attribution (kenney.nl/support). City/road/car kits are stylised.
- Quaternius: Stylized Nature MegaKit, Ultimate Nature Pack, Textured LowPoly Trees: CC0 (itch.io pages). Stylised style does not fit photoreal; usable for distant LOD proxies only. Check each page's licence field (some similar-looking itch packs are CC-BY).
- Fetch: itch.io manual downloads / direct zip links; no API.
- Also OpenGameArt items already used (Scouser urban textures, paramecij foliage CC0).

### 8. Public-domain US government imagery (USGS, NPS, NASA, USDA) - PRIORITY 2 for photo reference and textures
- USGS: authored material is US public domain, credit "U.S. Geological Survey" requested; third-party photos marked copyrighted exist; identifier is trademarked. NPS: public domain unless otherwise indicated; Arrowhead insignia requires written permission; third-party content exists. NASA: generally not copyrighted; meatball/worm logos protected; no endorsement; people's likeness restrictions.
- Repo: yes for items verified as federal works; per-item check (credits line in photo metadata). No logos.
- Fetch: USGS National Map / 3DEP / NAIP already used; photos via Wikimedia Commons categories with `PD-USGov` templates (API: commons.wikimedia.org/w/api.php) or Library of Congress / NPS Digital Image Archive / NASA Image Library API (images-api.nasa.gov).
- Use: rock, soil, desert, snow, canyon texture photos (rectify into tiling textures), skyline/cloud HDRI sources.

### 9. MUTCD / FHWA Standard Highway Signs (SHS) artwork - PRIORITY 1 for signs, repo OK
- Status: MUTCD text states traffic control device designs "shall be considered to be in the public domain" (as quoted in Wikimedia Commons licensing page); FHWA works are US federal works (17 USC 105). FHWA publishes SHS 2004 PDFs + 2012 Supplement + vector PDF/EPS layouts for sign fabricators; 11th Edition (2023) designs are being released in phases (mutcd.fhwa.dot.gov/shsm_interim/, kno-shs_2024-release-status) [exact EPS licence statement NOT found on the FHWA page].
- Traps: (1) fonts: FHWA Standard Alphabets (Series B-F) are designs, but third-party digital fonts (Roadgeek 2005, "Highway Gothic" font files) have their own licences; convert text to outlines from FHWA drawings or use a verified PD/OFL font. (2) State supplements (e.g. CA, TX MUTCD supplements) are state works, copyright varies. (3) Route shields: state shield designs are by state agencies; Interstate shield reported as FHWA-owned (Wikimedia note) [UNVERIFIED]; US-route/Interstate shields on OSM are fine as plain geometry, avoid anything with brand/logo (e.g. sponsor panels, "Adopt-a-Highway" names, logo signs for food/gas).
- Fetch: FHWA PDF/EPS direct; Wikimedia Commons SVG category "MUTCD signs" (tagged PD-USGov-MUTCD, check each file's tag) via Commons API. CARLA TrafficSign has European-leaning panels; US signs from MUTCD are a real gap.

### 10. Smithsonian Open Access (CC0) - PRIORITY 4
- CC0, commercial use, no attribution (si.edu FAQ via search; si.edu page 403 to fetch). ~3,400-3,600 CC0 3D models (3d.si.edu/cc0, glTF downloads), API via api.si.edu (api.data.gov key, free). CC0 covers copyright only: other rights (trademark, privacy, indigenous cultural heritage) may remain.
- Little for roads/vegetation: fossils, artefacts, rocks/minerals, some space hardware (NASA logos!). Use for museum-type landmarks or rock/mineral textures only.

### 11. OpenAerialMap - PRIORITY 4 (not for art)
- Default CC-BY 4.0 as "© OIN contributors" (openaerialmap.org/legal), but individual images may add NC/SA terms; Maxar-type uploads can be CC-BY-NC. Per-image licence check mandatory. US coverage is sparse and event-driven. Use only as optional imagery with credit; USGS NAIP/3DEP stays our US source (public domain).
- Fetch: `https://api.openaerialmap.org/meta?...` metadata (licence field), imagery as COG/TMS; account needed for API upload only.

### 12. Textures.com - REJECT
- Terms: Content may not be released "under Open Source Licences" and may not be distributed standalone or in texture packs; free tier = Indie licence with $150k annual revenue cap; no bundling with 3D engines. Incompatible with MIT public repo and free redistribution. Do not use, including converted derivatives in repo.

### 13. SpeedTree free content - REJECT / low priority
- Free store samples are tied to UE (historically UE4 subscription runtime) [terms UNVERIFIED]; not CC0; redistribution not allowed. UE 5.x includes SpeedTree import via Fab listings with Standard License where applicable; treat like Megascans (local only). Better: PVE (Procedural Vegetation Editor in UE 5.8) with our own parameters, Megaplants, Poly Haven trees, CARLA Trees.

## US road furniture coverage summary

| Item | Best clean source now | Gap |
|---|---|---|
| Guardrail (W-beam) | CARLA GuardRail (not fetched), custom spline mesh from MUTCD-like profile | Verify profile is US W-beam |
| Jersey / concrete barrier | Poly Haven concrete_road_barrier(_02), CARLA SM_ConcreteFence/StreetBarrier | none |
| Mailbox | none verified | model ourselves or Sketchfab CC0 search "usps mailbox" (beware USPS eagle logo) |
| Utility pole + lines | CARLA Pole/ElectricPole01 + BP_SplinePoweLine; Poly Haven modular_electricity_poles | US crossarm/transformer detail |
| Fire hydrant | Poly Haven fire_hydrant | colours by region via material tint |
| Signal heads | OSDS own (CARLA poles + own heads) | fine |
| Cones, barrels, signs | CARLA Dynamic/Construction, Poly Haven barrel_01/02 | MUTCD sign faces |
| Trees US | CARLA Trees (sugar maple, pine, cypress, palm), Poly Haven pine/fir/jacaranda/island trees, Megascans local | Oak, cottonwood, saguaro, Joshua tree, aspen, redwood |
| Shrubs/grass | CARLA Bushes/Grass (used), Poly Haven shrub/grass | desert scrub (Megascans local) |

## Licence traps (summary)
1. Fab Standard (incl. Megascans, City Sample on Fab): no standalone redistribution; public GitHub repo not safe; fetch locally.
2. "Free" Epic samples may be UE-only under the older Content EULA.
3. CC-BY-SA items in Credits.txt (Miata lamp textures) obligate share-alike on derivatives; do not extend to other assets.
4. Textures.com forbids open-source release.
5. CARLA: CC-BY needs credit and change notes; skip assets with logos (hotel LOGO, billboards, food-cart decals); do not ship vehicles/pedestrians.
6. Poly Haven API: User-Agent + "Powered by" credit only for live API use; CC0 files themselves free.
7. MUTCD: sign designs PD; third-party fonts and state supplements are not automatically PD.
8. Government PD media: logos (NASA, NPS arrowhead, USGS identifier) excluded; third-party photos on gov sites may be copyrighted.
9. Sketchfab: must read licence per model; CC-BY-SA and NC excluded; download needs an auth token.
10. Smithsonian CC0 does not clear trademarks/likeness.

## Proposed order of work
1. Fix #160: add Vegetation/Trees (+ 00_LegacyAssets/Trees, Unique), GuardRail, Dynamic/Construction, Pole/00_IndividualComponents, GenericMaterials/{000_Masters,00_Functions,Ground,Sidewalk}, Fence, Rock, Building/SpecialBuildings to fetch-carla.ps1; replace Bricks076 and add an ambientCG ID validator.
2. Poly Haven + ambientCG fetch script (`scripts/fetch-cc0.ps1`) from API with manifest (id, md5, licence) written to `licenses/`.
3. MUTCD sign set from FHWA PDF/EPS and Commons PD SVGs.
4. Local-only Megascans/Fab slot (`Content/ThirdParty/`, git-ignored) for contributors and the release build.
5. Sketchfab CC0 sweep for mailbox, US hydrant variants, utility pole transformers.
