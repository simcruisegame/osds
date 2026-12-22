"""Write data/knowledge/assets/carla.json: the asset knowledge map of every CARLA asset in Content/Carla.

Every asset gets a role and a status, so the map answers "what is this, may we use it, and where does it go":
  role    place (a builder stands it in the world by the kind's rules), furniture (a street or yard object drawn with
          the street-prop material), kit (a part another system draws from; OSDS builds its own today), adapt (usable
          after a change: a US sign face, a tint, a cut), material (a surface for the Material knowledge), mark (a
          decal: a Brush of God mark with its cause), dependency (a material, texture or function a used asset
          needs), unusable (with the exact reason).
  status  placed (a builder puts it in the world), dependency (cooked because a placed asset needs it), mapped
          (known with rules; no builder uses it yet), unusable.
  tier    light (in every install), full (the Full install only), none (never cooked).

Kinds hold the builder's rules (where, places, OSM tags, density per 100 m, spacing, setback, clusters, facing,
variation, cost, pairs) with a source for each number or "(estimate)". "entries" are the placeable rows
OsdsCarlaCatalog reads (the format of data/carla/props.json plus a "place" block and "tier"). Format and API:
docs/asset-map.md.

Inputs: data/carla/inventory.json (scripts/carla-inventory.py), the render pass's meta.json (sizes, triangles,
materials, textures; scripts/carla-prop-sheets.ps1), data/carla/props.json (what the game already places),
data/carla/licence-review.json (reviewed licence-scan hits). Run:
  python scripts/carla-asset-map.py [--meta D:/osds-youtube/work/4.3/carla/raw/meta.json]
"""
import argparse, json, os, re, sys
from collections import Counter, defaultdict

ALL = ['north', 'south', 'wet', 'dry', 'tropic']
PLACES = ['downtown', 'main_street', 'strip', 'suburb', 'park', 'rural', 'highway', 'race_venue']

# How far from the camera a sidewalk piece throws its shadow, m (estimate: past it the shadow is a few pixels).
STREET_SHADOW_M = 25

SOURCES = {
    'mutcd': 'FHWA, Manual on Uniform Traffic Control Devices, 2009 ed. with Revisions 1-3 (mutcd.fhwa.dot.gov)',
    'mutcd-6f': 'MUTCD 2009 Part 6 (temporary traffic control): 6F.61 arrow boards, 6F.63 channelizing devices, 6F.64 cones, 6F.65 tubular markers, 6F.67 drums; Table 6C-4 taper lengths',
    'prowag': 'US Access Board, Public Right-of-Way Accessibility Guidelines, R302.3: pedestrian access route at least 1.2 m (4 ft) wide',
    'nacto': 'NACTO Urban Street Design Guide (2013), Sidewalks: frontage, pedestrian-through and furniture zones',
    'greenbook': 'AASHTO, A Policy on Geometric Design of Highways and Streets (2018): at least 0.46 m (1.5 ft) from the kerb face to anything beside it',
    'hec22': 'FHWA HEC-22, Urban Drainage Design Manual, 3rd ed. (2013), ch. 4: inlet spacing from the allowed spread of water',
    'plss': 'BLM Manual of Surveying Instructions (2009): section-line road allowances of one chain, 66 ft (20.1 m)',
    'rdg': 'AASHTO Roadside Design Guide, 4th ed. (2011): barriers, clear zones',
    'mash': 'AASHTO MASH (2016): the 31 in (0.79 m) W-beam (MGS) and 32 in (0.81 m) concrete safety-shape barriers',
    'hba': 'Highway Beautification Act of 1965, 23 U.S.C. 131 and 23 CFR 750.705: states set billboard size, lighting and spacing (commonly 500 ft on interstates and freeways)',
    'osha-toilet': 'OSHA 29 CFR 1926.51(c): toilets at construction job sites, one per 20 workers',
    'usda-zones': 'USDA Plant Hardiness Zone Map (2023); USDA Forest Service Silvics of North America (Agriculture Handbook 654)',
    'epa-msw': 'EPA, Facts and Figures about Materials, Waste and Recycling (2018): curbside collection weekly in most US towns',
}

# ---------------------------------------------------------------------------------------------------------------
# Kinds: what a thing is and how a builder uses it. place: the "place" block of each entry (OsdsAssetDressing).
# real_h_m: the real height range (a size check of the model); size_m: bring the model to this size (largest axis).
# ---------------------------------------------------------------------------------------------------------------
def K(thing, tier, cull, shadow, collide, real_h=None, place=None, osm=(), pairs=(), sources=(), note='', size_m=None,
      scale=(0.95, 1.05), furniture=None, yaw=0):
    return dict(thing=thing, tier=tier, cull_m=cull, shadow=shadow, collide=collide, real_h_m=real_h, place=place,
                osm=list(osm), pairs=list(pairs), sources=list(sources), note=note, size_m=size_m, scale=scale,
                furniture=furniture, yaw_deg=yaw)


KINDS = {
    # --- Road work (OsdsAssetDressing::WorkZones: where "work_zone"; the zone's rules are in code with MUTCD) ---
    'cone': K('traffic cone or tubular marker, 28 in', 'light', 250, True, False, (0.45, 1.25),
              dict(where='work_zone', places=PLACES), osm=['highway=construction'], pairs=['drum', 'work_sign'],
              sources=['mutcd-6f'], note='at least 18 in high, 28 in on freeways and high-speed roads (6F.64, 6F.65)'),
    'drum': K('channelizing drum, orange and white', 'light', 300, True, False, (0.9, 1.3),
              dict(where='work_zone', places=PLACES), osm=['highway=construction'], pairs=['cone', 'arrow_board'],
              sources=['mutcd-6f'], note='at least 36 in high and 18 in across (6F.67)'),
    'work_sign': K('ROAD WORK sign stand (orange diamond)', 'light', 400, True, False, (1.2, 2.4),
                   dict(where='work_zone', places=PLACES, facing='road'), sources=['mutcd-6f'],
                   note='W20-1 ROAD WORK AHEAD, 48 in on freeways (Table 6F-1); the face is drawn blank orange: adapt with the MUTCD legend'),
    'arrow_board': K('arrow board trailer', 'full', 600, True, True, (2.0, 4.0),
                     dict(where='work_zone', places=PLACES), sources=['mutcd-6f'], note='Type C 96 x 48 in for high-speed roads (6F.61)'),
    'portable_toilet': K('portable toilet', 'full', 300, True, True, (2.1, 2.5),
                         dict(where='work_zone', places=PLACES), sources=['osha-toilet'], pairs=['roll_off']),
    'roll_off': K('roll-off debris container', 'full', 500, True, True, (1.0, 2.0),
                  dict(where='work_zone', places=PLACES), osm=['landuse=construction'], pairs=['portable_toilet']),
    # --- Back of commercial buildings (OsdsScenery::BuildPlant calls PlaceKind; where "back_lot") ---
    'dumpster': K('front-load dumpster', 'light', 300, True, True, (1.1, 2.3), dict(where='back_lot', places=['downtown', 'main_street', 'strip']),
                  osm=['amenity=waste_disposal'], pairs=['trash_bag', 'cardboard']),
    'trash_bag': K('full trash bag', 'light', 120, False, False, (0.3, 0.9), dict(where='back_lot'), pairs=['dumpster'], scale=(0.85, 1.15)),
    'pallet': K('wooden pallet, 48 x 40 in', 'light', 200, True, False, (0.1, 0.2), dict(where='back_lot'), pairs=['cardboard'],
                note='GMA pallet 48 x 40 in (1.22 x 1.02 m), the US standard (estimate of share)'),
    'barrel': K('55 gal steel drum', 'full', 200, True, True, (0.8, 1.0), dict(where='back_lot'), note='ANSI MH2: 34.5 in tall, 23 in across'),
    'cardboard': K('flattened or creased box', 'full', 120, False, False, (0.05, 0.8), dict(where='back_lot'), pairs=['dumpster']),
    # --- Sidewalks and frontages (OsdsAssetDressing::RoadSides) ---
    'kerb_bags': K('trash bags out at the kerb on collection day', 'light', 120, False, False, (0.3, 0.9),
                   dict(where='sidewalk', places=['main_street', 'suburb', 'downtown'], per_100m=0.35, setback_m=0.3, setback_span_m=0.3,
                        cluster_min=2, cluster_max=5, cluster_r_m=1.2, facing='random', radius_m=0.4, facts={'region:northeast': 2.0}),
                   sources=['epa-msw'], note='density: a share of homes put bags out on the day (estimate); bags at the kerb are mostly a northeastern city habit (estimate)'),
    'litter': K('litter: a paper bag, a newspaper, a crushed box', 'full', 60, False, False, (0.0, 0.4),
                dict(where='sidewalk', places=['downtown', 'main_street', 'strip'], per_100m=1.2, setback_m=0.2, setback_span_m=1.0,
                     cluster_min=1, cluster_max=2, cluster_r_m=1.5, facing='random', radius_m=0.25),
                note='per 100 m: by eye from street photographs (estimate)'),
    'planter': K('sidewalk planter with a shrub', 'full', 200, True, True, (0.6, 1.3),
                 dict(where='frontage', places=['downtown', 'main_street'], per_100m=2.0, setback_m=0.2, spacing_m=8.0,
                      cluster_min=1, cluster_max=2, cluster_r_m=1.0, facing='road', radius_m=0.5),
                 sources=['nacto'], note='in the frontage zone, against the building (NACTO); per 100 m an estimate'),
    # --- Furniture zone of commercial sidewalks (OsdsAssetDressing::RoadSides, where 'sidewalk'): what OSM rarely maps ---
    'sidewalk_bin': K('litter bin at the kerb', 'light', 200, True, True, (0.8, 1.2),
                      dict(where='sidewalk', places=['downtown', 'main_street', 'strip', 'park'], per_100m=2.5, spacing_m=30.0, setback_m=0.85,
                           cluster_min=1, cluster_max=1, facing='road', yaw_jitter_deg=20, radius_m=0.4),
                      osm=['amenity=waste_basket'], sources=['nacto', 'greenbook'],
                      note='in the furniture zone (NACTO), its near side 0.46 m behind the kerb face (greenbook); one every 30-60 m on a busy block, '
                           'more near corners (estimate from street photographs)'),
    'sidewalk_bench': K('bench in the furniture zone', 'light', 200, True, True, (0.8, 1.1),
                        dict(where='sidewalk', places=['downtown', 'main_street', 'park'], per_100m=1.4, spacing_m=40.0, setback_m=0.8,
                             cluster_min=1, cluster_max=1, facing='away', yaw_jitter_deg=3, depth_m=0.64),
                        osm=['amenity=bench'], sources=['nacto', 'greenbook'],
                        note='facing the walk, its back to the kerb (NACTO furniture zone); one or two per block face (estimate)'),
    'sidewalk_bollard': K('bollard at the kerb', 'light', 150, True, True, (0.7, 1.1),
                          dict(where='sidewalk', places=['downtown'], per_100m=0.25, spacing_m=60.0, setback_m=0.65,
                               cluster_min=2, cluster_max=4, cluster_r_m=2.5, facing='road', radius_m=0.2),
                          osm=['barrier=bollard'], sources=['nacto'],
                          note='short rows in front of plazas and entrances, 1.2-1.5 m apart (estimate)'),
    # --- Storm drains in the gutter (OsdsAssetDressing::Gutters) ---
    'gutter_inlet': K('storm-drain grate in the gutter pan', 'light', 120, False, False, (0.03, 0.2),
                      dict(where='gutter', per_100m=0.8, radius_m=0.5), osm=['manhole=drain'], sources=['hec22'],
                      note='one inlet each side every 100-150 m on a city street (estimate from HEC-22 spread limits)'),
    # --- Rural verges (OsdsAssetDressing::RoadSides, where "verge"/"roadside") ---
    'hay_bale': K('round hay bale', 'full', 600, True, True, (1.1, 1.9),
                  dict(where='roadside', places=['rural'], per_100m=0.12, setback_m=6.0, setback_span_m=25.0, cluster_min=1, cluster_max=5,
                       cluster_r_m=5.0, facing='random', seasons=['summer', 'autumn'], radius_m=0.9, facts={'climate:arid': 0.3}),
                  osm=['landuse=farmland', 'landuse=meadow'], note='a 5 x 6 ft round bale (estimate); fields by the road in summer and autumn'),
    'boulder': K('field boulder', 'full', 400, True, True, (0.5, 1.6),
                 dict(where='verge', places=['rural', 'highway'], per_100m=0.25, setback_m=2.0, setback_span_m=10.0, cluster_min=1, cluster_max=3,
                      cluster_r_m=2.0, facing='random', radius_m=0.8, facts={'climate:arid': 2.5}),
                 size_m=1.0, scale=(0.5, 1.6), osm=['natural=stone'], note='boulders > 256 mm (Wentworth); more in dry country (estimate)'),
    'billboard': K('roadside billboard, blank face', 'full', 2000, True, True, (8.0, 16.0),
                   dict(where='roadside', places=['highway', 'strip'], per_100m=0.1, spacing_m=152.0, setback_m=15.0, setback_span_m=20.0,
                        facing='road', yaw_jitter_deg=25.0, radius_m=3.0),
                   osm=['advertising=billboard'], sources=['hba'], note='blank panel: no brand or advert (CLAUDE.md); spacing 500 ft (hba)'),
    # --- Race venue paddock (OsdsAssetDressing::RoadSides, where "paddock") ---
    'jersey_barrier': K('concrete safety-shape barrier, 32 in', 'full', 400, True, True, (0.75, 1.25),
                        dict(where='paddock', places=['race_venue'], per_100m=0.6, setback_m=2.0, setback_span_m=6.0, cluster_min=3, cluster_max=8,
                             cluster_r_m=8.0, facing='along', radius_m=1.0),
                        osm=['barrier=jersey_barrier'], sources=['mash'], pairs=['crowd_barrier']),
    'crowd_barrier': K('steel crowd-control barrier', 'full', 250, True, True, (0.8, 1.3),
                       dict(where='paddock', places=['race_venue'], per_100m=0.5, setback_m=3.0, setback_span_m=8.0, cluster_min=3, cluster_max=7,
                            cluster_r_m=6.0, facing='along', radius_m=1.0), pairs=['jersey_barrier']),
    'water_barrier': K('water-filled plastic barrier', 'full', 300, True, True, (0.8, 1.3),
                       dict(where='paddock', places=['race_venue'], per_100m=0.3, setback_m=1.5, setback_span_m=5.0, cluster_min=2, cluster_max=6,
                            cluster_r_m=5.0, facing='along', radius_m=0.9), sources=['mutcd-6f'], note='also a work-zone longitudinal channelizer (6F.71)'),
    'crash_cushion': K('sand-barrel crash cushion', 'full', 300, True, True, (0.8, 1.2),
                       dict(where='paddock', places=['race_venue'], per_100m=0.15, setback_m=1.0, setback_span_m=3.0, cluster_min=3, cluster_max=9,
                            cluster_r_m=2.0, facing='random', radius_m=0.5), sources=['rdg'], note='at the pit-lane ends and wall openings'),
    'paddock_toilet': K('portable toilet bank', 'full', 300, True, True, (2.1, 2.5),
                        dict(where='paddock', places=['race_venue'], per_100m=0.12, setback_m=8.0, setback_span_m=15.0, cluster_min=2, cluster_max=6,
                             cluster_r_m=3.0, facing='road', radius_m=0.7), note='a bank of units by the paddock (estimate)'),
    'flagpole': K('tall flagpole', 'full', 800, True, True, (6.0, 12.0),
                  dict(where='paddock', places=['race_venue'], per_100m=0.05, setback_m=6.0, setback_span_m=10.0, facing='random', radius_m=0.4)),
    # --- Fences along roads (OsdsAssetDressing::FenceLines, where "fence_line"; per_100m = share of road sides fenced) ---
    'rail_fence': K('wooden rail fence', 'light', 500, True, True, (0.9, 1.6),
                    dict(where='fence_line', places=['rural'], per_100m=0.3, setback_m=6.7, radius_m=0.2),
                    osm=['barrier=fence', 'fence_type=split_rail'], sources=['plss'],
                    note='on the right-of-way line: 33 ft from the centre less the half road (plss, estimate for any one road)'),
    'chain_link': K('chain-link fence', 'full', 400, True, True, (1.2, 2.5),
                    dict(where='fence_line', places=['highway', 'strip', 'suburb'], per_100m=0.25, setback_m=9.0, radius_m=0.2),
                    osm=['barrier=fence', 'fence_type=chain_link'], note='freeway right-of-way fence (estimate of the offset)'),
    'wire_fence': K('wire fence on posts', 'full', 300, True, True, (0.9, 1.6),
                    dict(where='fence_line', places=['rural'], per_100m=0.3, setback_m=6.7, radius_m=0.2),
                    osm=['barrier=fence', 'fence_type=wire'], sources=['plss']),
    'board_fence': K('board or masonry garden fence', 'full', 300, True, True, (1.0, 2.5),
                     dict(where='fence_line', places=['suburb'], per_100m=0.0, setback_m=0.5, radius_m=0.2),
                     osm=['barrier=fence', 'barrier=wall'], note='only where OpenStreetMap maps a fence or wall (per_100m 0)'),
    'picket_fence': K('white picket fence', 'full', 250, True, True, (0.8, 1.3),
                      dict(where='fence_line', places=['suburb'], per_100m=0.0, setback_m=0.5, radius_m=0.2),
                      osm=['barrier=fence', 'fence_type=pickets']),
    # --- Yards (OsdsStreetFurniture's yard objects; rows in data/knowledge/yard-objects.json) ---
    'yard_grill': K('charcoal grill', 'full', 90, True, False, (0.8, 1.2), furniture='none'),
    'yard_doghouse': K('dog house', 'full', 90, True, False, (0.6, 1.2), furniture='none'),
    'yard_swing': K('porch swing on a frame', 'full', 90, True, False, (1.5, 2.3), furniture='none'),
    'yard_statue': K('garden gnome', 'full', 70, True, False, (0.2, 0.6), furniture='none'),
    'yard_plastic_chair': K('plastic chair', 'full', 90, True, False, (0.7, 1.0), furniture='none'),
    'yard_table_set': K('patio table with umbrella', 'full', 90, True, False, (0.7, 2.6), furniture='none'),
    # --- Already placed by other builders (data/carla/props.json, OsdsSignals) ---
    'grass': K('grass clump', 'light', 210, False, False), 'bush': K('shrub', 'light', 300, True, False),
    'pebble': K('pebble or cobble', 'light', 210, False, False), 'tree_leaf': K('broadleaf tree', 'light', 0, True, False),
    'tree_bare': K('broadleaf tree in winter', 'light', 0, True, False), 'tree_pine': K('pine', 'light', 0, True, False),
    'hydrant': K('fire hydrant', 'light', 300, True, True), 'bench': K('bench', 'light', 300, True, True),
    'bin': K('litter bin', 'light', 300, True, True), 'bollard': K('bollard', 'light', 250, True, True),
    'utility_box': K('utility cabinet', 'light', 300, True, True), 'guard_rail': K('W-beam guard rail', 'light', 0, True, True),
    # More plants for the near ground (OsdsTileDetail's verge grass and bushes: kinds grass and bush), banded by species.
    'ground_cover': K('low flowering ground cover (celandine, periwinkle, small shrubs)', 'full', 210, False, False, scale=(0.8, 1.2)),
    'shrub_more': K('shrub or clipped hedge', 'full', 300, True, False, scale=(0.8, 1.2)),
    'signal_part': K('traffic signal pole or arm (OsdsSignals)', 'light', 0, True, True),
}

# ---------------------------------------------------------------------------------------------------------------
# Rules: the first that matches the path below /Game/Carla/ decides. (regex, role, kind or None, why)
# ---------------------------------------------------------------------------------------------------------------
# A model that serves more than one kind: the same bag stands behind a shop and out at the kerb.
KIND_ALSO = {'trash_bag': ['kerb_bags'], 'portable_toilet': ['paddock_toilet'], 'jersey_barrier': [], 'cone': []}

# Map kinds that join a pool an older builder already draws from.
POOL = {'ground_cover': 'grass', 'shrub_more': 'bush'}

TOWN = 'one CARLA town\'s own piece, cut to that map (no use at another place)'
R = [
    # The street furniture props.json already places where OSM maps it, also set along commercial sidewalks by rule.
    (r'Static/SM_Bench01$', 'place', 'sidewalk_bench', ''),
    (r'Static/SM_TrashCan03$', 'place', 'sidewalk_bin', ''),
    (r'Static/SM_Bollard_Grey$', 'place', 'sidewalk_bollard', ''),
    # Unusable first.
    (r'Static/Building/Roofs/', 'unusable', None, 'flat roof-cap polygons of CARLA office towers, no material (OSDS roofs come from real footprints)'),
    (r'/Town12/|/00_MapsSpecificAssets/|/Unique/Town0|Town01_Wall|wallT03|fenceT0[13]_|CityWall|fountainBig_T03|_Town1[15]\b', 'unusable', None, TOWN),
    (r'UAB', 'unusable', None, 'carries the UAB university logo (no logos: CLAUDE.md)'),
    (r'Trash/Wastes/(SM_)?Cigar|Cigar_Butt', 'unusable', None, 'cigarette butts: 4096 px textures for 2 cm things nobody sees from a car'),
    (r'BrokenTile', 'unusable', None, 'its material was not shipped (missing parent)'),
    (r'Recycle', 'adapt', None, 'European side-loader recycling bins; usable only where OSM maps amenity=recycling with that style (mapped, not placed)'),
    (r'Fence_08/MI_Fence_(08_v3|10_v3)_4rent|_camera|_cam\b', 'unusable', None, 'fence panel with printed text (a rental or camera notice)'),
    (r'Blueprints/Weather', 'unusable', None, 'CARLA weather parameters (OSDS has its own sky and weather)'),
    (r'GenericMaterials/000_Masters/(Vehicles|Water)/', 'unusable', None, 'vehicle and water masters: OSDS draws its own car paint and water'),
    (r'GenericMaterials/000_Masters/Landscape/', 'unusable', None, 'landscape auto-material for CARLA maps; OSDS builds its own ground'),
    (r'GenericMaterials/000_Masters/Buildings/M_FakeInterior|ProceduralBuilding|Volumetric', 'unusable', None, 'CARLA building and volume masters for its own tools'),
    (r'/Impostor', 'unusable', None, 'impostor baking functions for CARLA trees (OSDS has its own far trees)'),
    # Placed directly by the asset map.
    (r'Construction/SM_ConstructionCone', 'place', 'cone', ''),
    (r'TrafficCones_02', 'adapt', None, 'a tubular marker with a plain colour and no textures; its material cannot draw as instances (no flag), so it would be grey'),
    (r'TrafficCones_01', 'place', 'drum', ''),
    (r'TrafficCones_03', 'place', 'arrow_board', ''),
    (r'Dynamic/00_LegacyAssets/Construction/SM_Warning(Construction|Accident)', 'place', 'work_sign', ''),
    (r'SM_PortableRestroom', 'place', 'portable_toilet', ''),
    (r'SM_DebrisContainer', 'place', 'roll_off', ''),
    (r'Trash/SM_Dumpster02', 'adapt', None, 'roll-top dumpster: its material renders near black on the sheet (check before use)'),
    (r'Trash/SM_Dumpster', 'place', 'dumpster', ''),
    (r'Trash/SM_TrasdhBag', 'place', 'trash_bag', ''),
    (r'Sm_Pallet', 'place', 'pallet', ''),
    (r'Trash/SM_Barrel', 'adapt', None, 'steel drum with European hazard labels (orange X, toxic): repaint to a plain or DOT-labelled US drum before use'),
    (r'SM_CreasedBox', 'place', 'cardboard', ''),
    (r'Wastes/SM_(Garbage0\d|Newspaper|BagPaper|BagPlastic)', 'place', 'litter', ''),
    (r'SM_Skysc20_FlowerPot', 'place', 'planter', ''),
    (r'SideWalk/Gutters/SM_(GutterDrain_s|GutterWidth_Drain_s|GutterWidth_Manhole|Gutter_Manhole)', 'place', 'gutter_inlet', ''),
    (r'Farm/SM_hayBale', 'place', 'hay_bale', ''),
    (r'Static/Rock/SM_Rock0[124]_[A-H]$', 'place', 'boulder', ''),
    (r'Highway0[3-6].*Pole|Pole.*Highway0[3-6]', 'place', 'billboard', ''),
    (r'Construction/SM_ConcreteFence0[124]|Sm_ConcreteFence04|SecFence0[46]', 'place', 'jersey_barrier', ''),
    (r'Sm_ConcreteFence03|RoadBlocker', 'place', 'crowd_barrier', ''),
    (r'SecFence03', 'place', 'water_barrier', ''),
    (r'SecWaterDrums', 'place', 'crash_cushion', ''),
    (r'Flag_Tall', 'place', 'flagpole', ''),
    (r'RuralFence01_|Fence/00_LegacyAssets/SM_Fence0[12]', 'place', 'rail_fence', ''),
    (r'SM_fence07_', 'place', 'chain_link', ''),
    (r'WiredFence/SM_Wired_Fence', 'place', 'wire_fence', ''),
    (r'SM_fence0[3-6]_|SM_FenceWood', 'place', 'board_fence', ''),
    (r'SM_FenceMiddle', 'place', 'picket_fence', ''),
    (r'PlantsAndFlowers/SM_(celanide|empodium|perwinkle|shrub)01_[A-I]$', 'place', 'ground_cover', ''),
    (r'Vegetation/Bushes/SM_(Bush07_[A-G]|Boxwood01)$', 'place', 'shrub_more', ''),
    (r'Vegetation/Bushes/SM_HedgeBush01$', 'adapt', None, 'its leaf and body materials call a wind function that was not fetched: they do not compile, so it would draw grey'),
    (r'Garden/SM_Barbecue', 'furniture', 'yard_grill', ''),
    (r'Garden/SM_DogHouse', 'furniture', 'yard_doghouse', ''),
    (r'Garden/SM_SwingCouch', 'furniture', 'yard_swing', ''),
    (r'Garden/SM_Gnome', 'furniture', 'yard_statue', ''),
    (r'Garden/SM_PlasticChair', 'furniture', 'yard_plastic_chair', ''),
    (r'Garden/SM_PlasticTable', 'furniture', 'yard_table_set', ''),
    # Mapped: known, with a home in the knowledge base, no builder yet.
    (r'Garden/SM_(Trampoline|Pergola)', 'adapt', None, 'back-yard things: OSDS builds no back yards yet (mapped: leisure=garden, behind the house)'),
    (r'Scaffolding', 'kit', None, 'scaffold kit for a building under construction (building=construction); no builder yet'),
    (r'ConstructionLight', 'kit', None, 'barricade warning light (MUTCD 6F.83) to sit on a drum or barricade; no builder yet'),
    (r'Sm_ConcreteFence05|ConcreteFence05', 'adapt', None, 'jersey barrier painted red and white (not a US pattern): retint grey before use'),
    (r'GreenFence|TarpFences|TarpFence', 'kit', None, 'temporary construction and event fence (landuse=construction, race paddock): fence-line pieces for a later pass'),
    (r'NestedFence', 'kit', None, 'chain-link with ivy, 42,000 triangles per 10 m: too heavy for a road-long line; a yard or lot fence'),
    (r'BasketFence', 'kit', None, 'sports-court fence (leisure=pitch, sport=basketball); no builder yet'),
    (r'Fence/(00_LegacyAssets/)?SM_(Fence_Small|FenceCorner|UrbanFence0[12]|WireFence|Wall0[1-3]|Wall3|WallBridge)|Fence/SM_Fence_Small|WiredFence/SM_Fence_Pole', 'kit', None, 'fence and wall parts (corners, posts, bridge parapets): for a fence or bridge builder'),
    (r'GuardRail/SM_(Guardrail|GuardRail_high|Guardrail_End|SecFence0[125])', 'kit', None, 'barrier parts beside the W-beam OSDS uses (thrie beam, terminals, rails): for OsdsGuardRails variants'),
    (r'Static/Wall/SM_BarrierCurb|WallBarrier', 'kit', None, 'barrier curb and concrete wall pieces (barrier=wall, median)'),
    (r'Wall/00_LegacyAssets/SM_(Highway_Wall|WallHighWay|WallShort|WallTall)', 'kit', None, 'highway sound-wall panels (barrier=wall, wall=noise_barrier)'),
    (r'Wall/00_LegacyAssets/SM_(ParkWall|ColumnTunnel)', 'kit', None, 'park wall and tunnel column pieces (barrier=wall, tunnel=yes)'),
    (r'Wall/00_LegacyAssets/SM_Wall', 'kit', None, 'masonry wall panels (barrier=wall)'),
    (r'SideWalk/(Curbs|Gutters)/', 'kit', None, 'curb and gutter pieces: OSDS builds kerb and gutter as road geometry (a reference kit for its look)'),
    (r'TrafficLight/TrafficLights2025/', 'kit', None, 'modular US-style signal heads, back plates, mast arms (a richer kit for OsdsSignals)'),
    (r'TrafficLight/', 'kit', None, 'older signal parts (OsdsSignals uses the pole set)'),
    (r'TrafficSign/(Signs|00_IndividualComponents|TrafficSignPanel|00_LegacyAssets)/', 'adapt', None, 'sign blank or panel: keep the shape, put a MUTCD face on it (OsdsRoadSigns draws its own signs today)'),
    (r'Signs/', 'adapt', None, 'sign shapes and atlas for MUTCD faces'),
    (r'StreetLight/.*SM_FreewayLights', 'kit', None, 'twin-arm freeway light (OsdsStreetLights builds its own lights)'),
    (r'StreetLight/.*SM_Bollard', 'kit', None, 'striped bollard (a scale reference in CARLA)'),
    (r'StreetLight/', 'kit', None, 'street-light parts and IES light profiles (a light builder could use the profiles)'),
    (r'Pole/00_IndividualComponents/ElectricPole', 'kit', None, 'wood utility pole with transformer (OsdsScenery draws its own poles and wires)'),
    (r'Pole/', 'kit', None, 'poles (sign, light and signal posts): parts for the sign and light builders'),
    (r'Building/Props/', 'kit', None, 'building parts (stairs, columns, floors, door, lamp): a kit for the building builder'),
    (r'Static/Rock/', 'kit', None, 'large rock outcrops (natural=bare_rock, cliff faces)'),
    (r'PlantsAndFlowers/SM_(PlantCorn|Poppy|Rushes|WheatField0\d|Dandelion|plantPot_bloom)$', 'unusable', None, 'old card plant: its cards draw as solid dark sheets (seen on the render sheet)'),
    (r'Vegetation/Leaves/', 'mark', None, 'fallen leaves: the Brush of God mark kerb_leaves (autumn)'),
    (r'Vegetation/', 'adapt', None, 'plant: placed by species and climate zone once its colours are measured (see vegetation)'),
    (r'FX/Decals/', 'mark', None, ''),
    (r'Static/Static/', 'kit', None, 'street furniture'),
    (r'Static/Dynamic/', 'kit', None, 'small dynamic props'),
    (r'GenericMaterials/(Facade|Roads|Gutters_Curbs)/', 'material', None, ''),
    (r'GenericMaterials/', 'dependency', None, 'shared masters, functions and textures the CARLA materials need'),
    (r'Road/ManholeCover', 'kit', None, 'manhole covers (manhole=*): a road-surface builder could set them'),
]

# Vegetation species: climate bands by native and planted range (usda-zones). Used by the adapt rows of plants.
SPECIES = [
    (r'AcerSaccharum', 'sugar maple', ['north'], 'zones 3-8, the northeast and the upper midwest'),
    (r'JapaneseMaple', 'Japanese maple (planted)', ['north', 'south', 'wet'], 'zones 5-8, yards and parks'),
    (r'Maple|Acer', 'maple', ['north', 'south', 'wet'], 'eastern and northwestern forests'),
    (r'Quercus|Oak', 'oak', ['north', 'south', 'wet'], 'eastern forests'),
    (r'Ash', 'ash', ['north', 'south'], 'eastern forests (emerald ash borer has killed many)'),
    (r'Beech', 'American beech', ['north'], 'zones 3-9, the east'),
    (r'Sassafras', 'sassafras', ['north', 'south'], 'the east'),
    (r'Wal+nut', 'black walnut', ['north'], 'the east and the midwest'),
    (r'CoconutPalm', 'coconut palm', ['tropic'], 'zones 10-11: south Florida, Hawaii'),
    (r'FanPalm|PalmTree', 'fan palm (Washingtonia)', ['dry', 'tropic', 'south'], 'zones 8-11: California, Arizona, Florida, the Gulf'),
    (r'Cypress', 'cypress', ['south', 'dry', 'wet'], 'bald cypress in the southeast; Italian cypress planted in California'),
    (r'Pine', 'pine', ['north', 'south', 'wet', 'dry'], 'every region has native pines'),
    (r'Aporosa', 'Asian tropical tree (Aporosa)', ['tropic'], 'not native to the US; as a generic tropical broadleaf in Hawaii only'),
    (r'Oleander', 'oleander', ['south', 'dry', 'tropic'], 'zones 8-11: highway medians in California, Texas, Florida'),
    (r'Phormium', 'New Zealand flax (planted)', ['dry', 'wet', 'tropic'], 'California and Pacific coast landscaping'),
    (r'Boxwood|Hedge', 'boxwood hedge', ['north', 'south', 'wet'], 'yards and foundation plantings'),
    (r'Willow', 'willow', ['north', 'wet'], 'wet ground by streams'),
    (r'Wheat', 'wheat', ['north', 'dry'], 'the plains (landuse=farmland, crop=wheat)'),
    (r'Corn', 'corn', ['north', 'south'], 'the corn belt (landuse=farmland, crop=maize)'),
    (r'Poppy', 'California poppy', ['dry'], 'California and the southwest'),
    (r'Dandelion', 'dandelion', ALL, 'lawns everywhere'),
    (r'Rushes', 'rushes', ['wet', 'south', 'north'], 'wet ground and ditches'),
    (r'celanide|empodium|perwinkle|shrub01|FlowerPlant|Flower', 'ground cover and flowers', ['north', 'south', 'wet'], 'beds and verges'),
    (r'Grass', 'grass', ALL, ''),
    (r'Bush', 'shrub', ['north', 'south', 'wet'], ''),
]

# Decals: the Brush of God mark (data/knowledge/brush.json, branch work/4.3-bog) each one paints, and why it is there.
MARKS = [
    (r'cracksBig', 'alligator', 'fatigue cracking under heavy wheel loads'),
    (r'RoadCrack|DecalRoad|Cracks/', 'crack_long', 'thermal and joint reflection cracking'),
    (r'PotHole', 'pothole', 'water in cracks, freeze and thaw, traffic'),
    (r'RoadPatch/DI_Patch', 'patch', 'a utility cut or pothole repair'),
    (r'Scratches', 'tyre_scrap', 'gouges from a crash or a dragged part'),
    (r'TarSnake', 'tar_snake', 'crack sealant'),
    (r'OilSplat|RoadDecal|RoadDrip', 'oil_drip', 'drips where cars stand or queue'),
    (r'DI_Gum', 'walk_gum', 'chewing gum on a busy sidewalk'),
    (r'GroundSplatter', 'splash', 'splash from the road'),
    (r'TireMark', 'skid', 'hard braking'),
    (r'RoadDirt|RoadLine|AsphaltDust', 'kerb_dust', 'grit swept to the kerb by traffic and rain'),
    (r'MudDecal|DI_Mud', 'driveway_fan', 'mud carried out of a dirt drive or field gate'),
    (r'DamageRoad', 'edge_break', 'the pavement edge breaking without a shoulder'),
    (r'ConcreteDamage', 'slab_spall', 'freeze-thaw and de-icing salt on concrete'),
    (r'Manhole|Grate|Sewer', None, 'a utility cover, not wear: for a road-surface builder (manhole=*)'),
    (r'Pavement/DI_Tiles', None, 'European sidewalk paving tiles (not a US sidewalk)'),
    (r'AccessRoad|RoadBlend', None, 'a CARLA road-junction blend helper'),
]

# Materials (the Material knowledge): CARLA material -> OSDS surface. Names only: an estimate until looked at.
SURFACES = [
    (r'Facade/MI_Brick', 'surface:brick_common'),
    (r'Facade/MI_Facade', 'surface:stucco_textured'),
    (r'Roads/MI_Road_Asphalt_A', 'surface:asphalt_fresh'),
    (r'Roads/MI_Road_Asphalt_B_LaneMarkingWhite|Roads/MI_Road_Rural_A_LaneMarkingWhite', 'surface:paint_white'),
    (r'Roads/MI_Road_Asphalt_B_LaneMarkingYellow|Roads/MI_Road_Rural_A_LaneMarkingYellow', 'surface:paint_yellow'),
    (r'Roads/MI_Road_Asphalt_B', 'surface:asphalt_mid'),
    (r'Roads/MI_Road_Rural_A', 'surface:asphalt_aged'),
    (r'Roads/MI_RoadAsphalt_Town', 'surface:asphalt_mid'),
    (r'Gutters_Curbs/', 'surface:concrete_sidewalk'),
]

# Only these are added to materials.json's libraries (checked by eye on the sheets or already in use).
LIBRARY_ADD = {
    'Static/GenericMaterials/Roads/MI_Road_Rural_A_LaneMarkingWhite': 'surface:paint_white',
    'Static/GenericMaterials/Roads/MI_Road_Rural_A_LaneMarkingYellow': 'surface:paint_yellow',
    'Static/GenericMaterials/Facade/MI_Brick02': 'surface:brick_common',
    'Static/GenericMaterials/Facade/MI_Brick03': 'surface:brick_common',
    'Static/GenericMaterials/Gutters_Curbs/Curb/MI_CurbDirty01': 'surface:concrete_sidewalk',
}


def rel(path):
    return path.split('/Game/Carla/', 1)[1].split('.', 1)[0]


def first(rules, text):
    for rule in rules:
        if re.search(rule[0], text):
            return rule
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--meta', default='D:/osds-youtube/work/4.3/carla/raw/meta.json')
    ap.add_argument('--out', default='data/knowledge/assets/carla.json')
    ap.add_argument('--library', action='store_true', help='also add LIBRARY_ADD to materials.json and the texture manifest')
    args = ap.parse_args()

    inv = json.load(open('data/carla/inventory.json', encoding='utf-8'))
    meta = {}
    if os.path.exists(args.meta):
        for group in json.load(open(args.meta, encoding='utf-8')).values():
            for name, m in group.items():
                if isinstance(m, dict) and m.get('path'):
                    meta[m['path']] = m
    props = json.load(open('data/carla/props.json', encoding='utf-8'))['entries']
    placed_by_props = {e['path']: e['kind'] for e in props if e['path'].startswith('/Game/')}
    props_yaw = {e['path']: e.get('yaw_deg', 0) for e in props if e['path'].startswith('/Game/')}
    signals = set()
    for line in open('Source/OSDS/Private/World/OsdsSignals.cpp', encoding='utf-8'):
        signals.update(re.findall(r'"(/Game/Carla/[^"]+)"', line))
    in_code = set()
    for root in ('Source/OSDS/Private/World',):
        for f in os.listdir(root):
            if f.endswith('.cpp') and 'Test' not in f:
                in_code.update(re.findall(r'"(/Game/Carla/[^"]+)"', open(os.path.join(root, f), encoding='utf-8').read()))
    # The game's own load check (OSDS.World.CarlaAssets writes these): a model whose material's parent does not
    # load in OSDS draws grey, whatever the render pass saw in its throwaway project.
    # Kept in data/carla/load-misses.json: once a model is marked, the shipped check no longer loads it,
    # so the Saved lists alone would forget it on the next run.
    miss_file = 'data/carla/load-misses.json'
    misses = json.load(open(miss_file, encoding='utf-8')) if os.path.exists(miss_file) else {'about': '', 'paths': []}
    miss = set(misses['paths'])
    for name in ('Saved/CarlaAssets.txt', 'Saved/CarlaAssetsShipped.txt'):
        if os.path.exists(name):
            for line in open(name, encoding='utf-8', errors='replace'):
                if line.startswith(('MISS', 'FAIL')):
                    miss.add(line.split()[1])
    if sorted(miss) != misses['paths']:
        misses['paths'] = sorted(miss)
        open(miss_file, 'w', encoding='utf-8').write(json.dumps(misses, indent=1) + '\n')
    review = {}
    if os.path.exists('data/carla/licence-review.json'):
        for row in json.load(open('data/carla/licence-review.json', encoding='utf-8'))['reviewed']:
            review[row['path']] = row

    assets = []
    entries = []
    by_path = {}
    for a in inv['assets']:
        p, t = a['path'], a['type']
        r_ = rel(p)
        row = {'path': p, 'type': t, 'bytes': a.get('bytes', 0)}
        m = meta.get(p)
        if m:
            row['size_m'] = m.get('size_m')
            row['tris'] = m.get('tris')
            row['lods'] = m.get('lods')
            row['materials'] = len(m.get('materials') or [])
            row['max_texture'] = m.get('max_texture')
            if m.get('missing_materials'):
                row['missing_materials'] = len(m['missing_materials'])
        rv = review.get(r_)
        if rv and rv.get('verdict') == 'exclude':
            row.update(role='unusable', status='unusable', tier='none', why=f"licence: {rv['why']}")
        elif p in placed_by_props or p in signals or p in in_code:
            kind = placed_by_props.get(p, 'signal_part' if p in signals else None)
            row.update(role='place', kind=kind, status='placed', tier='light', why='placed by the existing builders (data/carla/props.json, OsdsSignals, world resources)')
            rule = first(R, r_)
            if rule and rule[1] == 'place' and m and m.get('size_m') and not m.get('missing_materials'):
                # Also a kind of the map (a rock the ground scatter shrinks to a pebble is a boulder by the road).
                also = make_entry(p, rule[2], KINDS[rule[2]], m)
                # The model's front as the existing builders know it (props.json yaw_deg), so facing rules agree.
                if props_yaw.get(p):
                    also['yaw_deg'] = props_yaw[p]
                entries.append(also)
                row['also'] = rule[2]
        elif a.get('part') == 'town_tile':
            row.update(role='unusable', status='unusable', tier='none', why=TOWN)
        elif a.get('part') == 'lod':
            row.update(role='dependency', status='mapped', tier='none', why='a level of detail of another mesh')
        else:
            rule = first(R, r_)
            role, kind, why = (rule[1], rule[2], rule[3]) if rule else ('dependency', None, '')
            if t in ('texture', 'material', 'material_instance', 'material_function', 'parameter_collection', 'other') and role in ('place', 'furniture', 'kit', 'adapt'):
                role, kind, why = 'dependency', None, 'a material or texture of the models in this folder'
            if t == 'blueprint' and role != 'unusable':
                role, kind, why = 'unusable', None, 'a CARLA simulator actor blueprint (CARLA C++ classes); OSDS uses the meshes directly'
            if t == 'static_mesh' and r_.split('/')[-1].startswith('SMF_'):
                role, kind, why = 'unusable', None, 'a fracture/geometry-collection asset, not a static mesh (does not load as one)'
            if t == 'static_mesh' and re.search(r'_(BaseColor|Normal|OcclusionRoughnessMetallic)$', r_):
                role, kind, why = 'dependency', None, 'a texture named like a mesh'
            row.update(role=role, kind=kind, why=why)
            if role == 'mark' and t in ('decal', 'material_instance', 'material'):
                mk = first(MARKS, r_)
                if mk and mk[1]:
                    row.update(mark=mk[1], cause=mk[2], why=f'Brush of God mark {mk[1]}: {mk[2]}')
                elif mk:
                    row.update(role='unusable' if 'European' in mk[2] or 'helper' in mk[2] else 'kit', why=mk[2])
            elif role == 'mark' and 'Leaves' in r_:
                row.update(mark='kerb_leaves', cause='leaf fall in autumn')
            if role == 'material':
                s = first(SURFACES, r_)
                row['surface'] = s[1] if s else None
                if not s:
                    row['role'] = 'dependency'
            if role == 'adapt' and 'Vegetation' in r_:
                sp = first(SPECIES, r_.split('/')[-1]) or first(SPECIES, r_)
                if sp:
                    row.update(species=sp[1], bands=sp[2], range=sp[3])
            # Size and load checks for anything we place.
            if row['role'] in ('place', 'furniture') and t == 'static_mesh':
                k = KINDS[kind]
                if m is None:
                    row.update(status='mapped', tier='none', why='not measured by the render pass yet')
                elif m.get('tris') is None or not m.get('size_m'):
                    row.update(role='unusable', status='unusable', tier='none', why='does not load as a static mesh')
                elif p in miss:
                    row.update(role='unusable', status='unusable', tier='none', why="its material's parent does not load in OSDS (OSDS.World.CarlaAssets): it would draw grey")
                elif m.get('missing_materials'):
                    row.update(role='unusable', status='unusable', tier='none', why='a material was not shipped with the content (missing parent)')
                else:
                    row.update(status='placed', tier=k['tier'])
                    made = [make_entry(p, kind, k, m)] + [make_entry(p, also, KINDS[also], m) for also in KIND_ALSO.get(kind, [])]
                    lead = made[0]
                    h = None if 'size_m' in lead else m['size_m'][2] * (lead['max_scale'] + lead['min_scale']) / 2
                    if k['real_h_m'] and h is not None:
                        lo, hi = k['real_h_m']
                        row['size_check'] = 'ok' if lo <= h <= hi else f'height {h:.2f} m outside {lo}-{hi} m'
                        if not (lo <= h <= hi):
                            # Bring it into the real range: scale to the range's middle.
                            f = ((lo + hi) / 2) / max(h, 1e-3)
                            for e in made:
                                if e.get('place', {}).get('where') == 'fence_line':
                                    e['scale_xyz'] = [1.0, 1.0, round(f, 3)]  # a fence keeps its length: only its height
                                else:
                                    e['min_scale'] = round(e['min_scale'] * f, 3)
                                    e['max_scale'] = round(e['max_scale'] * f, 3)
                            row['size_check'] += f'; scaled x{f:.2f}'
                    entries.extend(made)
        if 'status' not in row:
            row['status'] = {'unusable': 'unusable', 'dependency': 'mapped'}.get(row['role'], 'mapped')
            row.setdefault('tier', 'none' if row['role'] == 'unusable' else 'full')
        assets.append(row)
        by_path[p] = row

    # Dependencies: materials and textures of placed meshes are cooked with them (the tier of the lightest user).
    users = defaultdict(set)
    for row in assets:
        if row['status'] == 'placed' and row['type'] == 'static_mesh':
            m = meta.get(row['path']) or {}
            for dep in (m.get('materials') or []) + list((m.get('textures') or {}).keys()):
                users[dep].add(row['tier'])
    for row in assets:
        tiers = users.get(row['path'])
        if tiers and row['status'] != 'placed':
            row.update(status='dependency', tier='light' if 'light' in tiers else 'full')
            if row['role'] == 'unusable':
                row['why'] += ' (but a placed model needs it, so it is cooked as a dependency)'
    # The rest that the cook pulls only through references: everything mapped is in the Full install.
    for row in assets:
        if row['status'] == 'mapped':
            row['tier'] = 'full' if row['role'] != 'unusable' else 'none'

    out = {
        'version': 1,
        'about': ('The asset knowledge map of the CARLA content (CC BY 4.0, CARLA Team): every asset with its role, status, '
                  'tier and rules, made by scripts/carla-asset-map.py. Format and API: docs/asset-map.md. "entries" are '
                  'the rows OsdsCarlaCatalog places (data/carla/props.json format plus "place" and "tier").'),
        'licence': 'CARLA content: CC BY 4.0 (Content/Carla/LICENSE.txt); attribution in licenses/CARLA.txt and CREDITS.md',
        'sources': SOURCES,
        'places': PLACES,
        'bands': ALL,
        'kinds': {k: {kk: vv for kk, vv in v.items() if vv not in (None, [], '')} for k, v in KINDS.items()},
        'species': [{'match': s[0], 'species': s[1], 'bands': s[2], 'range': s[3]} for s in SPECIES],
        'marks': [{'match': m_[0], 'mark': m_[1], 'cause': m_[2]} for m_ in MARKS],
        'surfaces': [{'match': s[0], 'surface': s[1]} for s in SURFACES],
        'summary': summarize(assets),
        'entries': entries,
        'assets': assets,
    }
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with open(args.out, 'w', encoding='utf-8') as f:
        f.write(compact(out))
    if args.library:
        add_library()
    s = out['summary']
    print(f"assets {s['total']}: used directly {s['used_directly']}, after adapting {s['after_adapting']}, "
          f"mapped {s['mapped']}, unusable {s['unusable']}; entries {len(entries)}; "
          f"light {s['bytes_mb']['light']} MB, full {s['bytes_mb']['full']} MB (source bytes)")
    print('out', args.out)


# Placed models whose CARLA material cannot draw as instances (no usage flag, or it does not compile: the engine's
# grey stands in, and a packaged game cannot set the flag). They take the game's own prop material with these maps:
# folder and name, the suffixes (colour, normal, ORM), roughness where there is no ORM (estimate).
OWN_MATERIAL = [
    (r'/SM_Highway0[3-6]_Pole', 'Static/TrafficSign/00_GenericComponents/HighwaySign/T_HighwaySign', ('_d', '_n', '_orm'), None),
    (r'/SM_Rock0[124]_[A-H]\.', 'Static/Rock/00_GenericComponents/Rock_01_02/T_Rock', ('_d', '_n'), 0.9),
    (r'/SM_Flag_Tall', 'Static/Pole/00_LegacyAssets/00_IndividualComponents/FlagTall/T_Flag', ('_D', '_N', '_ORME'), None),
    (r'/SM_SecWaterDrums01', 'Static/GuardRail/Materials/SecWaterDrum01/T_SecWaterDrums01', ('_d', '_n', '_orm'), None),
    (r'/SM_SecWaterDrums03', 'Static/GuardRail/Materials/SecWaterDrum03/T_SecWaterDrums03', ('_d', '_n', '_orm'), None),
    (r'/SM_TrafficCones_03', 'Static/Dynamic/00_LegacyAssets/Construction/Materials/TrafficCone_3/T_TrafficCones_03', ('_d', '_n', '_orm'), None),
]


def make_entry(path, kind, k, m):
    name = path.rsplit('.', 1)[1]
    bands = []
    if 'Vegetation' in path:
        sp = first(SPECIES, name) or first(SPECIES, path)
        bands = sp[2] if sp else []
    pool = kind in POOL
    own = first(OWN_MATERIAL, path)
    kind = POOL.get(kind, kind)
    e = {'key': name, 'path': path, 'kind': kind, 'bands': bands, 'cull_m': k['cull_m'], 'shadow': k['shadow'],
         'shadow_m': 40, 'collide': k['collide'], 'min_scale': k['scale'][0], 'max_scale': k['scale'][1], 'tier': k['tier']}
    if k.get('size_m'):
        e['size_m'] = k['size_m']
    if pool:
        e['pool'] = True
    # What stands upright on a sidewalk keeps its shadow, near the car only: in full sun a bin or a planter without one
    # seems to hang in the air, beside racks and umbrellas that throw theirs. The kinds that lie flat (litter, bags) ask for none.
    street = (k.get('place') or {}).get('where') in ('sidewalk', 'frontage')
    if street and e['shadow']:
        e['shadow_m'] = STREET_SHADOW_M
    # Cost: no shadow from other small props (under 1.5 m tall and 2.5 m across) or thin fences; fences culled by 250 m.
    sx0, sy0, sz0 = m['size_m']
    if not pool and e['shadow'] and (k.get('place') or {}).get('where') == 'fence_line':
        e['shadow'] = False
        e['cull_m'] = min(e['cull_m'], 250)
    elif not pool and not street and e['shadow'] and sz0 * e['max_scale'] < 1.5 and max(sx0, sy0) * e['max_scale'] < 2.5:
        e['shadow'] = False
    sx, sy, sz = m['size_m']
    if k.get('furniture'):
        e.update(furniture=True, yaw_deg=k['yaw_deg'], tint=k['furniture'], native=[128, 128, 128], rough=0.6, metal=0.0)
        return e
    if own:
        base = own[1].rsplit('/', 1)[1]
        e['textures'] = [f'/Game/Carla/{own[1]}{s}.{base}{s}' for s in own[2]]
        if own[3] is not None:
            e['rough'] = own[3]
    if k.get('place'):
        pl = dict(k['place'])
        pl.setdefault('radius_m', round(max(sx, sy) / 2, 2))
        if pl['where'] == 'fence_line':
            pl['length_m'] = round(max(sx, sy), 2)
            if sy > sx:
                e['yaw_deg'] = 90
        if pl['where'] == 'gutter':
            # The grate's top flush with the gutter pan (the model's box stands on the pan otherwise).
            pl['z_offset_m'] = round(-(sz - 0.03), 3)
            if sx > sy:
                e['yaw_deg'] = 90
        if pl['where'] in ('paddock',) and pl.get('facing') == 'along' and sy > sx:
            e['yaw_deg'] = 90
        e['place'] = pl
    return e


def summarize(assets):
    c = Counter()
    by_role = Counter()
    reasons = Counter()
    mb = Counter()
    for a in assets:
        by_role[(a['role'], a['status'])] += 1
        if a['status'] in ('placed', 'dependency'):
            if a['role'] in ('adapt', 'furniture') or a.get('size_check', '').find('scaled') >= 0:
                c['after_adapting'] += 1
            else:
                c['used_directly'] += 1
        elif a['status'] == 'unusable':
            c['unusable'] += 1
            reasons[a['why']] += 1
        else:
            c['mapped'] += 1
        if a['tier'] in ('light', 'full') and a['status'] in ('placed', 'dependency'):
            mb[a['tier']] += a.get('bytes', 0)
    return {
        'total': len(assets),
        'used_directly': c['used_directly'],
        'after_adapting': c['after_adapting'],
        'mapped': c['mapped'],
        'unusable': c['unusable'],
        'by_role_status': {f'{r}/{s}': n for (r, s), n in sorted(by_role.items())},
        'unusable_reasons': dict(reasons.most_common()),
        'bytes_mb': {'light': round(mb['light'] / 1e6, 1), 'full': round((mb['light'] + mb['full']) / 1e6, 1)},
        'note': 'used = placed in the world or cooked because a placed model needs it; mapped = in the knowledge base with rules, no builder yet; bytes: source .uasset sizes (cooked is smaller)',
    }


def compact(out):
    """One line per asset and entry: readable diffs without a 5 MB file."""
    head = {k: v for k, v in out.items() if k not in ('entries', 'assets')}
    s = json.dumps(head, indent=1, ensure_ascii=False)[:-2]
    s += ',\n "entries": [\n' + ',\n'.join('  ' + json.dumps(e, ensure_ascii=False) for e in out['entries']) + '\n ]'
    s += ',\n "assets": [\n' + ',\n'.join('  ' + json.dumps(a, ensure_ascii=False) for a in out['assets']) + '\n ]\n}\n'
    return s


def add_library():
    """Add LIBRARY_ADD to the texture manifest and to each surface's library, leaving the files' layout alone."""
    man_path = 'data/knowledge/texture-manifest.json'
    man = json.load(open(man_path, encoding='utf-8'))
    for ref in LIBRARY_ADD:
        if ref not in man['carla']:
            man['carla'].append(ref)
    man['carla'].sort()
    open(man_path, 'w', encoding='utf-8').write(json.dumps(man, indent=1, ensure_ascii=False) + '\n')
    mats_path = 'data/knowledge/materials.json'
    s = open(mats_path, encoding='utf-8').read()
    for ref, surface in LIBRARY_ADD.items():
        i = s.index('"library": [', s.index(f'"{surface}"'))
        k = s.index(']', i)
        lib = s[i:k]
        if f'"carla:{ref}"' not in lib:
            lib += ('' if lib.endswith('[') else ', ') + f'"carla:{ref}"'
            s = s[:i] + lib + s[k:]
    json.loads(s)
    open(mats_path, 'w', encoding='utf-8').write(s)
    print('library:', len(LIBRARY_ADD), 'CARLA materials in materials.json')


if __name__ == '__main__':
    sys.exit(main())
