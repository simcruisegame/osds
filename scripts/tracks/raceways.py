# Builds data/tracks/raceways.json: every closed race track in the US that OpenStreetMap maps
# (highway=raceway ways, ODbL) and that is not in the curated list (data/tracks/tracks.json).
# Each one gets what a curated track has for a lap: a start/finish line, a bearing, a loop and a
# course, so the game gives it a lap gate, a start box and the start beacon ("every race track
# needs a beacon").
#
#   uv run --no-project --with shapely python scripts/tracks/raceways.py <cache dir>
#
# How (the same rules as curate.py, which this script imports):
#   - the raceway ways of each state, fetched once into the cache through Overpass;
#   - ways joined into tracks where they touch (within 30 m);
#   - a track is the outer boundary of its ways' polygons (pit lanes left out by name), if it has one;
#   - kept when the loop is at least MIN_LOOP_M long (a quarter-mile oval, 402 m, is the shortest
#     car oval; karting, BMX, motocross and drag strips left out by name);
#   - oval or road course by shape: an oval's loop fills most of its convex hull (FILL_OVAL, estimate);
#   - the start: the middle of the pit lane if mapped, else the middle of the straight that bows most
#     (curate.analyse); ovals run counter-clockwise, road courses the way a oneway tag says.
#   - width: OSM's width tag when mapped, else curate.width_m's typical width by kind (estimate).
import json, math, os, re, subprocess, sys, time
from shapely.geometry import LineString
from shapely.ops import polygonize, unary_union

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import curate  # noqa: E402

STATES = ['AL', 'AZ', 'AR', 'CA', 'CO', 'CT', 'DE', 'FL', 'GA', 'ID', 'IL', 'IN', 'IA', 'KS', 'KY', 'LA', 'ME', 'MD', 'MA', 'MI',
          'MN', 'MS', 'MO', 'MT', 'NE', 'NV', 'NH', 'NJ', 'NM', 'NY', 'NC', 'ND', 'OH', 'OK', 'OR', 'PA', 'RI', 'SC', 'SD', 'TN',
          'TX', 'UT', 'VT', 'VA', 'WA', 'WV', 'WI', 'WY', 'AK', 'HI', 'DC']
MIN_LOOP_M = 400.0
MIN_COURSE_POINTS = 8  # the same limit as the test OSDS.World.Tracks.MappedData
# States too big for one Overpass answer: their box (south, west, north, east), fetched in nine parts.
BOXES = {'TX': (25.8, -106.7, 36.6, -93.5), 'CA': (32.5, -124.5, 42.1, -114.1)}
# Longer than any race track of its kind: a proving ground's high-speed bowl (the longest US race oval, Talladega,
# is 2.66 mi; the longest US road course in use, Road America, 4.05 mi; margins are estimates).
MAX_OVAL_MI = 3.0
MAX_ROAD_MI = 6.0
FILL_OVAL = 0.9
JOIN_M = 30.0
# Near a curated track: the curated one is the track (its own infield courses and kart tracks are left to it).
CURATED_KEEP_OUT_M = 3000.0
NOT_CAR = re.compile(r'test track|proving|testing|skid ?pad|kart|bmx|motocross|\bmx\b|atv|bicycle|cycl|velodrome|horse|harness|drag|dragway|1/8|r/c|\brc\b|slot car|go-?cart|pedal|soap ?box', re.I)


def fetch_state(cache, state):
    path = os.path.join(cache, f'raceways-{state}.json')
    for _ in range(6):
        try:
            if '"elements"' in open(path, encoding='utf-8').read():
                return json.load(open(path, encoding='utf-8'))['elements']
        except (OSError, ValueError):
            pass
        q = f'[out:json][timeout:170];area["ISO3166-2"="US-{state}"][admin_level=4]->.a;way(area.a)[highway=raceway];out tags geom;'
        subprocess.run(['curl', '-s', '-m', '180', '-o', path, '--data-urlencode', 'data=' + q, curate.OVERPASS])
        time.sleep(5)
    # Too big for one answer (Texas timed out): the state's box in parts, each cached.
    if state in BOXES:
        out, s0, w0, n0, e0 = {}, *BOXES[state]
        for i in range(3):
            for j in range(3):
                b = (s0 + (n0 - s0) * i / 3, w0 + (e0 - w0) * j / 3, s0 + (n0 - s0) * (i + 1) / 3, w0 + (e0 - w0) * (j + 1) / 3)
                part = os.path.join(cache, f'raceways-{state}-{i}{j}.json')
                for _ in range(4):
                    try:
                        if '"elements"' in open(part, encoding='utf-8').read():
                            break
                    except (OSError, ValueError):
                        pass
                    q = f'[out:json][timeout:170];way({b[0]:.3f},{b[1]:.3f},{b[2]:.3f},{b[3]:.3f})[highway=raceway];out tags geom;'
                    subprocess.run(['curl', '-s', '-m', '180', '-o', part, '--data-urlencode', 'data=' + q, curate.OVERPASS])
                    time.sleep(5)
                try:
                    for w in json.load(open(part, encoding='utf-8'))['elements']:
                        out[w['id']] = w
                except (OSError, ValueError, KeyError):
                    print(f'{state} part {i}{j}: no answer')
        return list(out.values())
    print(f'{state}: Overpass gave no answer; left out')
    return []


def groups(elements):
    """Ways that touch (within JOIN_M) as one track each."""
    ways = [w for w in elements if 'geometry' in w and len(w['geometry']) >= 2]
    lat0 = sum(w['geometry'][0]['lat'] for w in ways) / max(len(ways), 1)
    kx, ky = 111320 * math.cos(math.radians(lat0)), 110540
    lines = [LineString([(p['lon'] * kx, p['lat'] * ky) for p in w['geometry']]) for w in ways]
    parent = list(range(len(ways)))

    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i
    # Ways sorted by x: only ways whose boxes overlap within JOIN_M are compared.
    order = sorted(range(len(ways)), key=lambda i: lines[i].bounds[0])
    for a_i, a in enumerate(order):
        ba = lines[a].bounds
        for b in order[a_i + 1:]:
            bb = lines[b].bounds
            if bb[0] > ba[2] + JOIN_M:
                break
            if bb[1] > ba[3] + JOIN_M or bb[3] < ba[1] - JOIN_M:
                continue
            if lines[a].distance(lines[b]) <= JOIN_M:
                parent[find(a)] = find(b)
    out = {}
    for i in range(len(ways)):
        out.setdefault(find(i), []).append(ways[i])
    return list(out.values())


def main():
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    cache = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.environ.get('TEMP', '/tmp'), 'osds-tracks')
    os.makedirs(cache, exist_ok=True)
    curated = [(t['start'][0], t['start'][1]) for t in json.load(open(os.path.join(root, 'data', 'tracks', 'tracks.json'), encoding='utf-8'))['tracks']]
    out, seen = [], set()
    for state in STATES:
        elements = fetch_state(cache, state)
        kept = 0
        for g in groups(elements):
            names = [w.get('tags', {}).get('name', '') for w in g]
            car_ways = [w for w, n in zip(g, names) if not NOT_CAR.search(n) and not NOT_CAR.search(w.get('tags', {}).get('sport', ''))]
            if not car_ways:
                continue
            lat = sum(p['lat'] for w in car_ways for p in w['geometry']) / sum(len(w['geometry']) for w in car_ways)
            lon = sum(p['lon'] for w in car_ways for p in w['geometry']) / sum(len(w['geometry']) for w in car_ways)
            kx = 111320 * math.cos(math.radians(lat))
            if any(math.hypot((lon - c[1]) * kx, (lat - c[0]) * 110540) < CURATED_KEEP_OUT_M for c in curated):
                continue
            # Oval or road course: how much of its hull the loop fills.
            ky = 110540
            polys = list(polygonize(unary_union([LineString([((p['lon'] - lon) * kx, (p['lat'] - lat) * ky) for p in w['geometry']])
                                                  for w in car_ways if 'pit' not in w.get('tags', {}).get('name', '').lower()])))
            if not polys:
                continue  # no closed loop: a drag strip, a hill climb, a piece of a track
            big = unary_union(polys)
            big = max([big] if big.geom_type == 'Polygon' else list(big.geoms), key=lambda p: p.area)
            if big.exterior.length < MIN_LOOP_M:
                continue
            oval = big.area / max(big.convex_hull.area, 1.0) >= FILL_OVAL
            try:
                # The road-course rules for all: curate's oval rules drop ways named dirt, 1/4 mile and the
                # like, which here are the track itself. A loop is counter-clockwise either way.
                a = curate.analyse(car_ways, lat, lon, oval=False)
            except (ValueError, IndexError):
                continue
            if a['mapped_mi'] * 1609.344 < MIN_LOOP_M or a['mapped_mi'] > (MAX_OVAL_MI if oval else MAX_ROAD_MI):
                continue
            # A closed outline of a strip (a drag strip or runway drawn as an area) has only its corners: not a lap.
            if len(a['loop']) < MIN_COURSE_POINTS:
                continue
            ids = sorted(w['id'] for w in car_ways)
            tid = f'osm{ids[0]}'
            if tid in seen:
                continue
            seen.add(tid)
            name = max(set(n for n in names if n and not NOT_CAR.search(n)) or {''}, key=lambda n: (names.count(n), len(n)))
            widths = []
            for w in car_ways:
                try:
                    widths.append(float(re.sub(r'[^0-9.]', '', w.get('tags', {}).get('width', '')) or 'nan'))
                except ValueError:
                    pass
            widths = [x for x in widths if 5.0 <= x <= 30.0]
            kind = 'oval' if oval else 'road'
            miles = a['mapped_mi']
            e = dict(id=tid, name=name or ('Oval track' if oval else 'Race track'), place=state, kind=kind, length_mi=miles, mapped_mi=miles,
                     start=a['start'], bearing=a['bearing'], centre=a['centre'],
                     width_m=round(sorted(widths)[len(widths) // 2], 1) if widths else curate.width_m(kind, miles, tid),
                     sources=['OpenStreetMap highway=raceway ways (ODbL), fetched ' + time.strftime('%Y-%m-%d')], auto=True)
            surfaces = [w.get('tags', {}).get('surface', '') for w in car_ways]
            if any(x in ('dirt', 'clay', 'ground', 'earth', 'gravel', 'unpaved') for x in surfaces) or re.search(r'\bdirt\b', name, re.I):
                e['surface'] = 'dirt'
            # The driven course for every one (also an oval's: its banking is unknown, so it is not a banked loop).
            e['course'] = a['loop']
            out.append(e)
            kept += 1
        print(f'{state}: {kept} tracks')
    doc = dict(version=1, note='Race tracks found in OpenStreetMap (highway=raceway ways, ODbL) beyond the curated list, made by scripts/tracks/raceways.py. Banking is unknown (flat); width is mapped or typical (estimate). OSDS is not affiliated with or endorsed by any track.', tracks=out)
    path = os.path.join(root, 'data', 'tracks', 'raceways.json')
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(doc, f, separators=(',', ':'), ensure_ascii=False)
        f.write('\n')
    print(path, len(out), 'tracks')


if __name__ == '__main__':
    main()
