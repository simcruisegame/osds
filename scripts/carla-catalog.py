"""Write data/carla/props.json: the CARLA models OSDS places by rule, by kind and climate band.

Scans a CARLA content checkout (default D:/sc/carla-content) for named static meshes; levels of detail
(_Lod) and trunk-only parts (Base) are left out, and so is anything on data/carla/skip.json (logos,
adverts, other makers' textures). Bands: north, south, wet, dry, tropic (OsdsCarlaCatalog::BandAt).
Run: python scripts/carla-catalog.py [checkout] [--candidates]
  --candidates  write data/carla/candidates.txt (every mesh a rule would take) for the sweep:
                set OSDS_CARLA_SWEEP=1 and run the test OSDS.World.CarlaAssets, which writes
                Saved/CarlaAssets.txt; then run this again without the flag to write props.json from
                the meshes that loaded with all their materials, with their size (size_m) and their
                lowest point (min_z_m) so a placed model can sit on the ground whatever its pivot.
"""
import json, os, re, sys

args = [a for a in sys.argv[1:] if not a.startswith('--')]
CANDIDATES = '--candidates' in sys.argv
root = args[0] if args else 'D:/sc/carla-content'
static = os.path.join(root, 'Static')
ALL = ['north', 'south', 'wet', 'dry', 'tropic']
RULES = [
    # (regex on the asset name, kind, bands, cull m, shadow, collide, min scale, max scale)
    (r'^SM_GrassCluster\d+_[A-Z]$', 'grass', ['north', 'south', 'wet', 'tropic'], 60, False, False, 0.8, 1.2),
    (r'^SM_Grass0[1-5]_[A-Z]$', 'grass', ['north', 'south', 'wet', 'tropic'], 60, False, False, 0.8, 1.2),
    (r'^SM_SmallGrassv\d$', 'grass', ALL, 50, False, False, 0.8, 1.2),
    (r'^SM_Rushes$', 'grass', ['wet', 'south'], 60, False, False, 0.8, 1.1),
    (r'^SM_Bush0[1-6](_[A-Z])?$', 'bush', ['north', 'south', 'wet'], 150, True, False, 0.8, 1.2),
    (r'^SM_Bush03_[LM]_[A-Z]$', 'bush', ['north', 'south', 'wet'], 150, True, False, 0.8, 1.2),
    (r'^SM_BushOleander_\d+$', 'bush', ['south', 'tropic', 'dry'], 150, True, False, 0.8, 1.2),
    (r'^SM_Phormium_\d+$', 'bush', ['tropic', 'wet'], 120, True, False, 0.8, 1.2),
    (r'^SM_PineBush01$', 'bush', ['dry', 'north'], 150, True, False, 0.8, 1.2),
    (r'^SM_WillowBush01$', 'bush', ['wet', 'north'], 150, True, False, 0.8, 1.2),
    (r'^SM_CypressBush01$', 'bush', ['south'], 150, True, False, 0.8, 1.2),
    # Trees (palms stay with OsdsTileDetail::BuildPalms). Sugar maple and pine are eastern and northern
    # US species, cypress the south.
    (r'^SM_AcerSaccharum01_(S_)?[A-F]$', 'tree', ['north', 'wet', 'south'], 450, True, False, 0.85, 1.2),
    (r'^SM_Pine0[23]_[A-C]$', 'tree', ['north', 'wet', 'dry'], 450, True, False, 0.85, 1.2),
    (r'^SM_Cypress02_[AB]$', 'tree', ['south', 'wet'], 450, True, False, 0.85, 1.2),
    (r'^SM_TreeSmall$', 'tree', ALL, 300, True, False, 0.8, 1.3),
    # Stone, on verges and field edges.
    (r'^SM_Rock0[1-4]_[A-H]$', 'rock', ALL, 250, True, True, 0.5, 1.6),
    # Rubbish and street debris (small: drawn close).
    (r'^SM_Garbage0[1-8]$', 'debris', ALL, 45, False, False, 0.8, 1.2),
    (r'^SM_(BagPaper|BagPlastic|TrasdhBag|CreasedBox01|BrokenTile0[1-4])$', 'debris', ALL, 45, False, False, 0.8, 1.2),
    (r'^SM_Newspaper0[23](_v2)?$', 'debris', ALL, 35, False, False, 0.9, 1.1),
    (r'^SM_Cigar_Butts_v0[1-4]$', 'debris', ALL, 20, False, False, 1.0, 1.0),
    # Bins and containers.
    (r'^SM_(Dumpster|Dumpster02|Recycle_Cardboard|Recycle_Organic|Recycle_Others|Recycle_Plastic|RecycleGlass)$', 'bin', ALL, 120, True, True, 0.95, 1.05),
    (r'^SM_Barrel$', 'bin', ALL, 80, True, True, 0.95, 1.05),
    # Works.
    (r'^SM_(ConstructionCone|TrafficCones_0[1-3])$', 'cone', ALL, 100, True, True, 1.0, 1.0),
    (r'^S[Mm]_(ConcreteFence0[1-5]|StreetBarrier)$', 'barrier', ALL, 150, True, True, 1.0, 1.0),
    (r'^SM_(DebrisContainer|Pallet|PortableRestroom)$', 'works', ALL, 120, True, True, 1.0, 1.0),
    # Yard and farm.
    (r'^SM_(DogHouse|PlasticChair|PlasticTable|Barbecue|Trampoline|Gnome|SwingCouch)$', 'yard', ALL, 80, True, False, 0.95, 1.05),
    (r'^SM_hayBale$', 'hay', ['north', 'south', 'wet', 'dry'], 150, True, True, 0.95, 1.05),
    # Utility poles (the US wooden pole with a crossarm is ElectricPole01).
    (r'^SM_ElectricPole01_[A-E]$', 'pole', ALL, 220, True, True, 1.0, 1.0),
    (r'^SM_AddPole01$', 'pole', ALL, 220, True, True, 1.0, 1.0),
    # Rural fence runs (the piece's length is in size_m).
    (r'^SM_(RuralFence01_[AB]|WireFence|Wired_Fence)$', 'fence', ALL, 160, False, False, 1.0, 1.0),
    # Leaves on the ground.
    (r'^SM_Leaves0[1-3]$', 'leaves', ['north', 'wet', 'south'], 40, False, False, 0.9, 1.3),
]
# Only models that load with all their materials (OSDS.World.CarlaAssets writes Saved/CarlaAssets.txt).
complete = None
sizes = {}
if not CANDIDATES and os.path.exists('Saved/CarlaAssets.txt'):
    SIZE = re.compile(r'([\d.]+)x([\d.]+)x([\d.]+) m min\((-?[\d.]+),(-?[\d.]+),(-?[\d.]+)\)')
    complete = set()
    for line in open('Saved/CarlaAssets.txt', encoding='utf-8', errors='replace'):
        if line.startswith('OK'):
            complete.add(line.split()[1])
            m = SIZE.search(line)
            if m:
                sizes[line.split()[1]] = [float(m.group(i)) for i in (1, 2, 3, 6)]
skips = [e['path'].lower() for e in json.load(open('data/carla/skip.json', encoding='utf-8'))['skip']]
entries = []
for dirpath, _, files in os.walk(static):
    for f in sorted(files):
        if not f.endswith('.uasset'):
            continue
        name = f[:-7]
        if '_Lod' in name or 'LOD' in name:
            continue
        for pat, kind, bands, cull, shadow, collide, lo, hi in RULES:
            if re.match(pat, name):
                rel = os.path.relpath(os.path.join(dirpath, name), static).replace(os.sep, '/')
                if any(('static/' + rel).lower().startswith(sk) for sk in skips):
                    break
                path = f'/Game/Carla/Static/{rel}.{name}'
                if complete is not None and path not in complete:
                    break
                entry = {'key': name, 'path': path, 'kind': kind, 'bands': bands,
                         'cull_m': cull, 'shadow': shadow, 'collide': collide, 'min_scale': lo, 'max_scale': hi}
                if path in sizes:
                    entry['size_m'] = sizes[path][:3]
                    entry['min_z_m'] = sizes[path][3]
                entries.append(entry)
                break
if CANDIDATES:
    with open('data/carla/candidates.txt', 'w', encoding='utf-8', newline=chr(10)) as f:
        f.write(chr(10).join(e['path'] for e in entries) + chr(10))
    print('candidates', len(entries))
    sys.exit(0)
out = {'source': 'CARLA simulator content (bitbucket.org/carla-simulator/carla-content, ue5-dev), CC-BY 4.0, CARLA Team; fetched by scripts/fetch-carla.ps1',
       'made_by': 'scripts/carla-catalog.py', 'entries': entries}
os.makedirs('data/carla', exist_ok=True)
json.dump(out, open('data/carla/props.json', 'w', encoding='utf-8'), indent=1)
kinds = {}
for e in entries:
    kinds[e['kind']] = kinds.get(e['kind'], 0) + 1
print('entries', len(entries), kinds)
