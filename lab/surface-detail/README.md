# Issue 94 surface-detail experiment

**Decision. Keep the candidate out of 3.0 rendering.** The local result merits a
future worker-side cache experiment. The overhead image shows added texture and
makes the classification inspectable. The texture repeats at Tile scale, paths are
a concrete proxy, and the grass mask inherits broad map polygons. A driver-view
quality gain and behavior at Tile seams remain unverified.

## Reproduce

From the repository root on Windows with Python 3, NumPy and Pillow:

```powershell
python lab/surface-detail/benchmark.py --out Saved/SurfaceDetailA6
python lab/surface-detail/benchmark.py --out Saved/SurfaceDetailA6 --reuse-only
```

The run reads the checked-in inputs offline. It writes `surface-detail.bin`,
`comparison.png` and `report.json`. The preview uses the same Aerial crop for
both views. Its third panel shows the class mask. The optional geometry export in
`lab/surface-graph/resolve.py` supplies classifications, line widths and polygons.
Its default JSON and PNG outputs matched the pre-change outputs byte for byte.

## Reference run

Windows on Intel i9-10885H, Python 3.15.2, NumPy 2.5.4, Pillow 13.0.0.
Pillow runs serially and the numerical backends have a two-thread limit.
The first drive is represented by a fresh lab cache entry, with ordinary OS
filesystem caching. The build timer covers input hashing, the Place resolver
subprocess and its diagnostic PNG, classification, synthesis, encoding and
an atomic write. The repeat timer covers input hashing, cache validation and
decode, with the already-running Python interpreter. These are lab timings.

| Measurement | Result |
| --- | ---: |
| Five fresh entries, median (range) | 1,261 ms (918–1,468 ms) |
| 31 validated reuses, median (range) | 10.64 ms (7.25–28.71 ms) |
| Single reuse in a fresh interpreter, timed after imports | 60.96 ms |
| Layer bytes, including the lab header | 114,605 |
| Classified pixels at 512 × 512 | 97,068 / 262,144 (37.0%) |
| Changed RGB pixels in the preview | 89,926 / 262,144 (34.3%) |

Ground 50,533 pixels, road 41,396, concrete proxy 3,212 and verge 1,927.
The concrete proxy uses mapped footway and pedestrian widths with a heuristic
confidence of 0.50. The Tile has zero explicitly tagged concrete roads.
The verge is classified turf within 6 m of a classified road edge. Sand and
unclassified ground stay off. Water and building masks exclude 80,195 pixels.
Five builds were byte-identical. All 31 hits matched the built pixels. Changed input
keys and a corrupted payload produced misses. The preview changed zero pixels
outside classified areas. See [reference-run.json](reference-run.json) for
individual samples and input SHA-256 values.

## Inputs and provenance

- Tile z16/18180/27907, Miami Beach, center 25.78258, −80.13153. Road centerlines,
  widths, paths, water, buildings and land-cover polygons come from
  `data/tiles/18180_27907.json`, with the repository's OpenFreeMap/OpenMapTiles
  attribution for © OpenStreetMap contributors, ODbL 1.0. Widths and class
  decisions carry the limitations of that bundled snapshot.
  [Repository credits](../../licenses/Road%20Atlas.txt) · [OSM attribution and license](https://www.openstreetmap.org/copyright)
- Aerial comes from the matching quarter of
  `data/tiles/aerial/unbaked/a-4545-6976.jpg`. The atlas helper identifies the
  continental source as USGS National Map Imagery Only. The repo's unbake pass
  edits baked shadows. The original acquisition date is unavailable in this
  fixture. The spike uses Aerial luminance to attenuate the exemplar residual.
  [Atlas provider code](../../helper/atlas.mjs) · [USGS imagery service](https://basemap.nationalmap.gov/arcgis/rest/services/USGSImageryOnly/MapServer)
- Place comes from `data/knowledge/place-graph.json` and the existing lab
  surface rules, evaluated for November. The resolver returned 75 features,
  including tropical turf, asphalt variants and coastal sand. These rule
  predictions describe representative materials. They carry no survey validation
  of the individual surfaces.
  [Place graph](../../docs/place-graph.md) · [Prior CPU work](../../docs/research/local-ai-cpu.md)
- Three ambientCG CC0 1.0 color maps supply texture. Each 1K-JPG color member
  was converted to RGB and downsampled to 128 × 128 with Pillow BOX. The lab
  stores those derived RGB files and centers their grayscale values for the
  detail residual. The experiment uses zero learned weights.
  [Asphalt012](https://ambientcg.com/view?id=Asphalt012) · [Concrete034](https://ambientcg.com/view?id=Concrete034) · [Grass004](https://ambientcg.com/view?id=Grass004) · [ambientCG license](https://docs.ambientcg.com/license/)
- Local CARLA content review used checkout `D:/sc/carla-content` at
  `639d6eff5aae672da4219e9ace4a2ee891367548`. The CARLA Team's CC BY 4.0
  `Static/GenericMaterials/Facade/Textures/T_Facade05_d.uasset` already feeds
  concrete facade weathering in OSDS. Its documented role is a reference for
  the existing asset path. The benchmark uses the ambientCG maps for the
  ground detail payload.
  [CARLA credits](../../licenses/CARLA.txt)

| ambientCG source archive | Source color member SHA-256 |
| --- | --- |
| Asphalt012_1K-JPG.zip | `c7a142a1c12f517024d1b4c92472c700af86cfe3bfc12263c4260e414d4c2c59` |
| Concrete034_1K-JPG.zip | `8ceb9186d990b31fce785e06fdc6974c160f1d27c43f6160266f164deba713aa` |
| Grass004_1K-JPG.zip | `9e1c60da44b34a9738b1256ba827541f097dc583521b1d281e61b5f4b4217bc5` |

## World Cache handoff

The benchmark branch is based on coordinator integration revision `0365301`.
World Cache is available for review in `0c3f29e` and the writer depends on the
selected implementations for [#87](https://github.com/simcruisegame/osds/issues/87)
and [#91](https://github.com/simcruisegame/osds/issues/91). The lab file uses its
own header, input digest and payload SHA-256. For a game integration, the cache
core already accepts opaque payloads under the zoom-16 Tile, `surface-detail`
layer and generator version. Proposed dependency for the World Cache owner:

- Use the existing `Load`, `Store` and `TileSeed` on workers. Reuse the existing
  atomic write, CRC, eviction and Ring protection.
- Let the layer own its versioned payload and record the effective Aerial,
  land-cover and Place inputs, exemplar version and relevant settings. Reject a
  stale payload when the corresponding input identities are available. Define the
  fallback identity when those inputs are unavailable on an offline revisit.
- Keep this as an opaque layer. The current lab RGB PNG stores class ID in red,
  signed residual around 128 in green and confidence in blue. A game payload
  can choose its own schema without changing the cache header. Build and load
  timings, uploads, fade, eviction and second-drive network behavior still
  need validation through the game integration.

## Coordinator-owned Ultra comparison

Once an eligible candidate binary exists, run the same command from each
selected checkout for baseline and candidate, or from one candidate checkout
with the eventual runtime toggle set separately. The current game has no
switch for the lab candidate.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/preflight.ps1 -ShowWindow -Roads randomus -Seed 20261125 -RandomCount 3 -Cars nb2001_lowered -Graphics ultra -Resolution 1920x1080 -Seconds 60 -Utc 2026-11-25T17:00:00Z -KeepFrames
```

Compare matching route, position, camera, weather, time and preset. Keep the
current shipping detail kit active for both passes. Capture contact sheets and
matching driver-view frames, the game logs and Preflight reports. A promotion
requires an art-director preference for the candidate on the random US roads,
material boundaries that follow the road and verge, and no visible repeating
stamp, bleed, seam or late pop. A cold-to-warm drive should show one build on
the cold visit, then cache hits with zero new surface-detail generation or
network fetches on revisit. Owner approval is the release gate. This CPU
spike used no Unreal build, headless slot or visible GPU session.
