# Material knowledge: the data format

All the details. The short page with pictures: [materials.md](../materials.md).

`data/knowledge/materials.json` is the table behind ADR 0008 ("it's a material, not a line"): how light meets each real surface, how it changes, and where its patina goes. Buildings read it (the Material layer, #178 part 1; `Source/OSDS/Public/World/OsdsMaterialLayer.h`); ground and terrain do not yet (part 2). How: `docs/research/materials/building-shading.md`. Research behind the numbers: `docs/research/materials/optics.md`.

## Check it

    python lab/surface-graph/check-materials.py        # no network; scripts/check.ps1 runs it
    python lab/surface-graph/test_check_materials.py   # the validator's own tests
    python lab/surface-graph/check-library.py --carla-content <clone>   # network: do the texture ids exist?

It fails on a number without a source, a number outside its range (albedo by class), a missing required field, a texture id that is not in `data/knowledge/texture-manifest.json`, an unknown patina rule, and a `surface:`, `state:` or `wear:` name in `lab/surface-graph/surface-rules.json` that the table does not cover. That file's material colours are the old prototype's; this table wins.

## Sources

Every number is the `value` of an object with a `source`:

    "roughness": {"value": 0.5, "source": "physicallybased"}

A source is a key of the top-level `sources` table, a URL, `(estimate)` with an optional note, or `(derived)` with how. Several are joined with `; `. A `(estimate)` beside a key means the source supports the range or behaviour, not the exact number. Most wet, age, dust, season and patina numbers are estimates: treat them as starting values to tune against photographs.

## Units and colour

- `albedo_linear`: linear RGB diffuse base colour, visible light (not broadband solar albedo). For `metalness` 1 it is the F0 colour. Glass and water have almost none; water's body colour is `transmission_color`. `albedo_srgb` is the same colour for people to read.
- `ior` and `f0`: specular reflectance at normal incidence of a dielectric.
- `roughness`: 0 mirror to 1 diffuse.
- `translucency`: fraction of light passing through (leaves, grass, glass, snow).
- `retroreflection`: `mcd/m2/lux` for road paint (RL), `cd/lx/m2` for signs (RA).
- `_m` ends a length in metres.

## A material

Keys are the `surface:*` names of the surface rules. Required: `name`, `class` (sets the albedo range), `albedo_linear`, `albedo_srgb`, `ior` and `f0` (or `metalness`), `roughness`, `library`, `wet`, `aged`, `dusty`, `season`, `patina`. Vegetation and snow also need `translucency`; road paint and sign sheeting need `retroreflection`.

- `library`: texture sets, `ambientcg:<id>`, `polyhaven:<id>` (both CC0) or `carla:<path>` (CC BY 4.0, not all of these folders are fetched yet). They are candidates chosen by name and category; nobody has compared them with the material yet. An empty list means no set was chosen.
- `wet`: `albedo_scale` multiplies the base colour, `roughness` replaces it. The film itself is the top-level `water_film`.
- `aged`: either `albedo_scale` or a replacement `albedo_linear`, and optionally `roughness`. `new` (where present) is the colour before any age.
- `dusty`: `amount` is how far the surface can blend toward the top-level `dust`.
- `season`: by season or `state:*` fact; `amount` is the blend toward its colour.
- `patina`: ids from the top-level `patina` table.

## Grip and sound

Optional, on the surfaces a tyre can roll on (walls, roofs, leaves, bark, signs and glass have none). One record drives look, grip and sound; the tyres and the audio do not read it yet. Today's values are all estimates.

- `grip`: `mu_dry`, `mu_wet` (peak tyre-road friction, 0-1.2, wet never above dry), `rolling_resistance` (coefficient, 0-0.4), `loose_layer_depth_m` (0 when nothing loose lies on top).
- `sound`: `hiss` (broadband tyre noise), `rumble`, `crackle` (loose stones and debris), each 0-1; `joint_spacing_m` (distance between joints the tyres cross, `null` where there are none). Joint lines should be drawn from this same number.

## A patina rule

    "ground_grime": {"where": "ground_contact", "driver": "rain",
                     "mask": {"height_m": ...}, "effect": {"albedo_scale": ...}, "why": "..."}

`where` is the surface selector the shader computes: `edge_convex`, `crevice`, `under_overhang`, `sun_facing`, `wheel_path`, `lane_centre`, `ground_contact`, `horizontal_up`, `low_spot`, `shaded`. `driver` is what makes it grow (age, traffic, rain, sun, or a place fact such as `near:sea`). `mask` shapes it (widths, heights, coverage 0-1); `effect` changes the material (`albedo_scale`, `roughness_add`, `roughness_to`, `desaturate`, `break_m` for an irregular edge, and `*_amount` blends toward dust, rust or green).

## Add or change a material

Edit the JSON, give each number its source, add any new texture id to the manifest only after `check-library.py` finds it, and run the checker. A new class needs an albedo range in `check-materials.py`, a new numeric field a range in its `FIELD_RANGES`.
