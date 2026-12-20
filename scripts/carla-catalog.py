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
SCALE_XYZ = {'SM_Bollard_Grey': [2.13, 2.13, 1.17]}
for key, path, kind, cull, collide, yaw, tint, native, rough, metal in FURNITURE:
    e = {'key': key, 'path': path, 'kind': kind, 'bands': [], 'cull_m': cull, 'shadow': True, 'shadow_m': 30,
         'collide': collide, 'min_scale': 1.0, 'max_scale': 1.0, 'furniture': True, 'yaw_deg': yaw, 'tint': tint,
         'native': native, 'rough': rough, 'metal': metal}
    if key in SCALE_XYZ:
        e['scale_xyz'] = SCALE_XYZ[key]
    entries.append(e)
out = {'source': 'CARLA simulator content (bitbucket.org/carla-simulator/carla-content, ue5-dev), CC-BY 4.0, CARLA Team; fetched by scripts/fetch-carla.ps1',
       'made_by': 'scripts/carla-catalog.py', 'entries': entries}
os.makedirs('data/carla', exist_ok=True)
json.dump(out, open('data/carla/props.json', 'w', encoding='utf-8'), indent=1)
kinds = {}
for e in entries:
    kinds[e['kind']] = kinds.get(e['kind'], 0) + 1
print('entries', len(entries), kinds)
