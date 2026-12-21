"""Write data/carla/props.json: the CARLA models OSDS places by rule, by kind and climate band.

Scans a CARLA content checkout (default D:/sc/carla-content) for named static meshes; levels of detail
(_Lod) and trunk-only parts (Base) are left out. Bands: north, south, wet, dry, tropic
(OsdsCarlaCatalog::BandAt). Run: python scripts/carla-catalog.py [checkout]
"""
import json, os, re, sys

root = sys.argv[1] if len(sys.argv) > 1 else 'D:/sc/carla-content'
static = os.path.join(root, 'Static')
ALL = ['north', 'south', 'wet', 'dry', 'tropic']
RULES = [
    # (regex on the asset name, kind, bands, cull m, shadow, collide, min scale, max scale)
    (r'^SM_GrassCluster\d+_[A-Z]$', 'grass', ['north', 'south', 'wet', 'tropic'], 210, False, False, 0.8, 1.2),
    (r'^SM_Grass0[1-5]_[A-Z]$', 'grass', ['north', 'south', 'wet', 'tropic'], 210, False, False, 0.8, 1.2),
    (r'^SM_SmallGrassv\d$', 'grass', ALL, 210, False, False, 0.8, 1.2),
    (r'^SM_Rushes$', 'grass', ['wet', 'south'], 210, False, False, 0.8, 1.1),
    (r'^SM_Bush0[1-6](_[A-Z])?$', 'bush', ['north', 'south', 'wet'], 300, True, False, 0.8, 1.2),
    # SM_Bush03_L_* and SM_Bush03_M_* are left out: their leaf materials come from Pine_OLD, whose textures
    # were made from Megascans scans (Fab licence, not CC BY; data/carla/skip.json).
    (r'^SM_BushOleander_\d+$', 'bush', ['south', 'tropic', 'dry'], 300, True, False, 0.8, 1.2),
    (r'^SM_Phormium_\d+$', 'bush', ['tropic', 'wet'], 300, True, False, 0.8, 1.2),
    (r'^SM_PineBush01$', 'bush', ['dry', 'north'], 300, True, False, 0.8, 1.2),
    (r'^SM_WillowBush01$', 'bush', ['wet', 'north'], 300, True, False, 0.8, 1.2),
    (r'^SM_CypressBush01$', 'bush', ['south'], 300, True, False, 0.8, 1.2),
    # Pebbles and cobbles of the close-up ground scatter (OsdsTileDetail::BuildGroundScatter): CARLA's
    # rocks brought to 0.15 m by size_m (estimate: cobbles are 64-256 mm, Wentworth grain-size scale).
    (r'^SM_Rock0[124]_[A-H]$', 'pebble', ALL, 210, False, False, 0.4, 1.6),
]
SIZE_M = {'pebble': 0.15}
# Street furniture (OsdsStreetProps): placed on OsdsStreetFurniture's spots instead of its code-built
# boxes, drawn with the game's prop material from the model's textures. The picks and why:
# lab/street-props/README.md. yaw_deg turns the model's front to +X (toward the road); tint says how
# a place's colour paints it; native is its own main colour (sRGB, from the render sheets; estimate).
# The mailbox is our own model (data/art/props/mailbox.glb, made in Blender; no third-party licence).
# SM_Parkingmeter is left out: its decals carry card-network logos and a parking brand.
FURNITURE = [
    # (key, path, kind, cull m, collide, yaw deg, tint, native sRGB, rough, metal)
    ('SM_FireHdrant', '/Game/Carla/Static/Static/00_LegacyAssets/SM_FireHdrant.SM_FireHdrant', 'hydrant', 300, True, 0, 'saturated', [150, 28, 26], 0.5, 0.0),
    ('SM_Bench01', '/Game/Carla/Static/Static/SM_Bench01.SM_Bench01', 'bench', 300, True, -90, 'saturated', [92, 56, 36], 0.6, 0.0),
    ('SM_TrashCan03', '/Game/Carla/Static/Static/SM_TrashCan03.SM_TrashCan03', 'bin', 300, True, 0, 'all', [46, 48, 50], 0.5, 0.6),
    ('SM_Bollard_Grey', '/Game/Carla/Static/Static/SM_Bollard_Grey.SM_Bollard_Grey', 'bollard', 250, True, 0, 'all', [120, 122, 122], 0.5, 0.6),
    ('SM_ElectricBox05', '/Game/Carla/Static/Static/Town_C/Props/SM_ElectricBox05.SM_ElectricBox05', 'utility_box', 300, True, -90, 'none', [40, 62, 52], 0.6, 0.0),
    ('mailbox', 'data/art/props/mailbox.glb', 'mailbox', 250, True, 0, 'slots', [128, 128, 128], 0.5, 0.0),
    # A race venue's dressing (OsdsTrackVenue, osds.Track.Dress), the paddock kinds of the asset map
    # (data/knowledge/assets/carla.json): toilet banks and crowd barriers behind the stands, sand-barrel
    # crash cushions at the pit road's ends.
    ('SM_PortableRestroom', '/Game/Carla/Static/Dynamic/Construction/SM_PortableRestroom.SM_PortableRestroom', 'venue_toilet', 300, False, 0, 'none', [60, 90, 130], 0.6, 0.0),
    ('SM_RoadBlocker_03', '/Game/Carla/Static/Dynamic/00_LegacyAssets/Construction/SM_RoadBlocker_03.SM_RoadBlocker_03', 'venue_crowd_barrier', 250, False, 0, 'none', [150, 152, 150], 0.5, 0.6),
    ('SM_SecWaterDrums01', '/Game/Carla/Static/GuardRail/SM_SecWaterDrums01.SM_SecWaterDrums01', 'venue_crash_cushion', 300, False, 0, 'none', [200, 170, 40], 0.6, 0.0),
    ('SM_SecWaterDrums02', '/Game/Carla/Static/GuardRail/SM_SecWaterDrums02.SM_SecWaterDrums02', 'venue_crash_cushion', 300, False, 0, 'none', [200, 170, 40], 0.6, 0.0),
    ('SM_SecWaterDrums03', '/Game/Carla/Static/GuardRail/SM_SecWaterDrums03.SM_SecWaterDrums03', 'venue_crash_cushion', 300, False, 0, 'none', [200, 170, 40], 0.6, 0.0),
    # Things round a home (data/knowledge/yard-objects.json says where): Poly Haven scans, CC0, packed by scripts/props/pack_props.py.
    ('rockingchair_01', 'data/art/props/rockingchair_01.glb', 'yard_rocking_chair', 90, False, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('plastic_monobloc_chair_01', 'data/art/props/plastic_monobloc_chair_01.glb', 'yard_plastic_chair', 90, False, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('painted_wooden_bench', 'data/art/props/painted_wooden_bench.glb', 'yard_bench', 90, False, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('outdoor_table_chair_set_01', 'data/art/props/outdoor_table_chair_set_01.glb', 'yard_table_set', 90, False, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('planter_box_01', 'data/art/props/planter_box_01.glb', 'yard_planter', 90, False, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('planter_box_02', 'data/art/props/planter_box_02.glb', 'yard_planter', 90, False, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('planter_box_03', 'data/art/props/planter_box_03.glb', 'yard_planter', 90, False, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('concrete_cat_statue', 'data/art/props/concrete_cat_statue.glb', 'yard_statue', 70, False, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('garden_gnome', 'data/art/props/garden_gnome.glb', 'yard_statue', 70, False, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('compost_bag_02', 'data/art/props/compost_bag_02.glb', 'yard_compost', 70, False, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('wine_barrel_01', 'data/art/props/wine_barrel_01.glb', 'yard_barrel', 90, True, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('metal_trash_can', 'data/art/props/metal_trash_can.glb', 'yard_trash_can', 100, True, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('propane_tank', 'data/art/props/propane_tank.glb', 'yard_propane', 70, False, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('old_tyre', 'data/art/props/old_tyre.glb', 'yard_tire', 70, False, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('wooden_picnic_table', 'data/art/props/wooden_picnic_table.glb', 'yard_picnic_table', 150, True, 0, 'none', [128, 128, 128], 0.6, 0.0),
    ('covered_car', 'data/art/props/covered_car.glb', 'yard_covered_car', 200, True, 0, 'none', [128, 128, 128], 0.6, 0.0),
]
# Near trees (AOsdsTrees), chosen on the render sheets of scripts/carla-prop-sheets.ps1: the red oaks, white ashes
# (leafy, and the same trees bare for winter) and spruce-like pines. Left out: SM_Maple01_*, SM_Oak*, SM_Pine01_L/M/S
# (Megascans-derived maps, skip.json); the old card trees, whose cards draw as solid sheets; SM_Pine02/03 and the
# cypresses (0.4 to 5 million triangles). lod: the level drawn (the ash's third, 15,000 to 31,000 triangles; the
# others are Nanite). Map means: linear, over the leaves (alpha) of the 8-bit source picture.
_ASH_BARK = {'T_WhiteAsh_Trunk_d': [0.38, 0.3655, 0.2582]}
_OAK = ({'T_Quercus_Leaf_d': [0.0936, 0.2088, 0.0011]},
        {'T_Quercus_Rubra_Bark_d': [0.2466, 0.2283, 0.2103], 'T_Quercus_Rubra_Twigs_d': [0.2251, 0.2567, 0.0472]})
_ASH = ({'T_WhiteAsh_Leaves_d': [0.0573, 0.1198, 0.0379]}, _ASH_BARK)
_PINE = ({'T_Pine_Needles_1_d': [0.1429, 0.1676, 0.0938], 'T_Pine_Needles_2_d': [0.1419, 0.1029, 0.0426],
          'T_Pine_Needles_Branch_d': [0.2048, 0.2245, 0.0945], 'T_Pine_Needles_Dry_d': [0.1087, 0.0881, 0.0669],
          'T_Pine_Cone_d': [0.1425, 0.0719, 0.0353]}, {'T_Pine_Bark_d': [0.0987, 0.096, 0.0956]})
TREES = [
    # (name, kind, bands, lod, (leaf maps, bark maps))
    ('SM_QuercusRubra01_A', 'tree_leaf', ['north', 'south', 'wet'], 0, _OAK),
    ('SM_QuercusRubra01_B', 'tree_leaf', ['north', 'south', 'wet'], 0, _OAK),
    ('SM_WhiteAsh01_A', 'tree_leaf', ['north', 'south', 'wet', 'dry'], 2, _ASH),
    ('SM_WhiteAsh02_A', 'tree_leaf', ['north', 'south', 'wet', 'dry'], 2, _ASH),
    ('SM_WhiteAsh01_B', 'tree_bare', ['north', 'south', 'wet', 'dry'], 2, ({}, _ASH_BARK)),
    ('SM_WhiteAsh02_B', 'tree_bare', ['north', 'south', 'wet', 'dry'], 2, ({}, _ASH_BARK)),
    ('SM_Pine01_A', 'tree_pine', ['north', 'south', 'wet', 'dry'], 0, _PINE),
    ('SM_Pine01_B', 'tree_pine', ['north', 'south', 'wet', 'dry'], 0, _PINE),
]
# Only models that load with all their materials (OSDS.World.CarlaAssets writes Saved/CarlaAssets.txt).
complete = None
if os.path.exists('Saved/CarlaAssets.txt'):
    complete = {l.split()[1] for l in open('Saved/CarlaAssets.txt', encoding='utf-8', errors='replace') if l.startswith('OK')}
entries = []
for dirpath, _, files in [w for top in ('Vegetation', 'Rock') for w in os.walk(os.path.join(static, top))]:
    for f in sorted(files):
        if not f.endswith('.uasset'):
            continue
        name = f[:-7]
        if '_Lod' in name or 'LOD' in name:
            continue
        for pat, kind, bands, cull, shadow, collide, lo, hi in RULES:
            if re.match(pat, name):
                rel = os.path.relpath(os.path.join(dirpath, name), static).replace(os.sep, '/')
                if complete is not None and f'/Game/Carla/Static/{rel}.{name}' not in complete:
                    break
                entries.append({'key': name, 'path': f'/Game/Carla/Static/{rel}.{name}', 'kind': kind, 'bands': bands,
                                'cull_m': cull, 'shadow': shadow, 'collide': collide, 'min_scale': lo, 'max_scale': hi})
                if kind in SIZE_M:
                    entries[-1]['size_m'] = SIZE_M[kind]
                break
# Per-axis size factors that bring a model to the real object's size (each names its source).
# SM_Bollard_Grey is 0.079 m across and 0.78 m tall; a US steel pipe bollard is a 6 in pipe
# (6.625 in = 0.168 m outside, ASME B36.10 NPS 6) standing 3 ft (0.914 m) above grade, with a
# smooth round cap: City of Raleigh standard detail GW-10.06 "Permanent bollard" (12/2022).
# SM_PortableRestroom is 1.39 x 1.89 x 3.29 m; a portable toilet stands 2.29 m (7 ft 6 in) on a 1.12 x 1.19 m
# (44 x 47 in) footprint: Satellite Industries Maxim 3000 spec sheet.
SCALE_XYZ = {'SM_Bollard_Grey': [2.13, 2.13, 1.17], 'SM_PortableRestroom': [0.8, 0.65, 0.7]}
for key, path, kind, cull, collide, yaw, tint, native, rough, metal in FURNITURE:
    e = {'key': key, 'path': path, 'kind': kind, 'bands': [], 'cull_m': cull, 'shadow': True, 'shadow_m': 30,
         'collide': collide, 'min_scale': 1.0, 'max_scale': 1.0, 'furniture': True, 'yaw_deg': yaw, 'tint': tint,
         'native': native, 'rough': rough, 'metal': metal}
    if key in SCALE_XYZ:
        e['scale_xyz'] = SCALE_XYZ[key]
    entries.append(e)
for name, kind, bands, lod, (leaf, bark) in TREES:
    entries.append({'key': name, 'path': f'/Game/Carla/Static/Vegetation/00_LegacyAssets/Trees/{name}.{name}', 'kind': kind,
                    'bands': bands, 'shadow': True, 'lod': lod, 'leaf_maps': leaf, 'bark_maps': bark})
# Guard rails (AOsdsGuardRails): the two-ridge W-beam of US roads on two posts with blocks. SM_Guardrail has three
# ridges (a thrie beam), the others stand too high or are bent.
entries.append({'key': 'SM_Guardrail02', 'path': '/Game/Carla/Static/GuardRail/SM_Guardrail02.SM_Guardrail02',
                'kind': 'guard_rail', 'bands': [], 'shadow': True})
out = {'source': 'CARLA simulator content (bitbucket.org/carla-simulator/carla-content, ue5-dev), CC-BY 4.0, CARLA Team; fetched by scripts/fetch-carla.ps1',
       'made_by': 'scripts/carla-catalog.py', 'entries': entries}
os.makedirs('data/carla', exist_ok=True)
json.dump(out, open('data/carla/props.json', 'w', encoding='utf-8'), indent=1)
kinds = {}
for e in entries:
    kinds[e['kind']] = kinds.get(e['kind'], 0) + 1
print('entries', len(entries), kinds)
