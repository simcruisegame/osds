"""Builds a "track card": what open data knows about one race track, as data/tracks/cards/<id>.json.

  uv run --no-project --with shapely python scripts/tracks/card.py <cache dir>                   all tracks of tracks.json
  uv run --no-project --with shapely python scripts/tracks/card.py <cache dir> daytona cota      some of them
  uv run --no-project --with shapely python scripts/tracks/card.py <cache dir> --at 43.3,-71.4 --out card.json    any raceway
  uv run --no-project --with shapely python scripts/tracks/card.py <cache dir> --table           only the coverage table

A card is {id, centre, course, facts, features}:
  facts     one entry per thing a raceway can have: {"know", "source", "count", ...}. "know" says how sure we are:
              measured   read from a survey (USGS 3DEP ground)
              published  a figure in print, one per part of the track, not a survey
              mapped     a person mapped it in OpenStreetMap with a tag that says what it is
              inferred   worked out by a rule here from mapped things (estimate)
              missing    open data has nothing: a builder needs a rule, or leaves it out
  features  the shapes behind the facts: {"id": "w123", "shape": "area|line|point", "g": [[lat, lon], ...], a few tags}.
            An area's g is its outer ring. Shapes are cut to the venue (VENUE_M round the course).

OpenStreetMap names are not copied: many are sponsor names. "missing" means not mapped; it does not mean the
real track lacks it. Data: (c) OpenStreetMap contributors, ODbL 1.0; the cards are a derived database under the ODbL.
"""
import argparse, json, math, os, re, sys
try:  # the map tools; --races needs none of them
    from shapely.geometry import LineString, MultiPolygon, Point, Polygon, shape
    from shapely.ops import polygonize, unary_union
    from shapely.validation import make_valid

    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import curate, overpass, raceways  # noqa: E402
except ImportError:
    if '--races' not in sys.argv:
        raise

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'data', 'tracks', 'cards')
SEARCH_M = 2500.0   # raceway ways are looked for this far from the given point (as curate.py)
VENUE_M = 400.0     # the venue: the course's filled outline and this far round it (estimate)
RUNOFF_M = 60.0     # a gravel or paved area this near the course is called run-off (estimate)
OSM = 'OpenStreetMap (ODbL)'
KEYS = 'building|leisure|landuse|natural|barrier|amenity|tourism|man_made|tunnel|waterway|area:highway|raceway|surface|power|highway|sport'

# Fact name -> what it is, in the order of the table.
FACTS = ['course', 'direction', 'layouts', 'pit_lane', 'surface', 'surface_change', 'width', 'track_area', 'kerbs', 'banking', 'pit_stalls', 'grandstands', 'buildings',
         'building_use', 'gravel', 'paved_runoff', 'grass', 'woods', 'barriers', 'fences', 'parking', 'camping', 'light_towers', 'street_lamps',
         'tunnels', 'bridges', 'water', 'paddock_roads']
KEEP = ('building', 'building:levels', 'height', 'min_height', 'roof:shape', 'building:material', 'building:colour', 'surface', 'barrier',
        'material', 'layer', 'capacity', 'covered', 'width', 'lanes', 'oneway', 'lit', 'tower:type', 'natural', 'landuse', 'leisure',
        'amenity', 'tourism', 'highway', 'fence_type', 'incline')
PAVED = ('asphalt', 'concrete', 'paved', 'concrete:plates', 'tarmac')
LOOSE = ('gravel', 'fine_gravel', 'sand', 'pebblestone')


def role_use(t):
    """What a building is for, from its tags; its name is read for a hint (not kept)."""
    b = t.get('building', '')
    if b in ('grandstand', 'stadium', 'bleachers'):
        return 'grandstand', 'mapped'
    for k in ('amenity', 'shop', 'tourism', 'office', 'healthcare'):
        if t.get(k) and not (k == 'amenity' and t[k] == 'parking'):
            return 'shop' if k == 'shop' else 'office' if k == 'office' else t[k], 'mapped'
    if b not in ('', 'yes', 'no'):
        return b, 'mapped'
    name = t.get('name', '')
    for use, words in (('garage', r'garage|paddock|\bpits?\b'), ('tower', r'tower|timing|scoring|control'), ('suites', r'suite|club|hospitality|lounge'),
                       ('media', r'media|press'), ('medical', r'medical|infield care|hospital'), ('toilets', r'restroom|toilet|shower'),
                       ('food', r'concession|caf|grill|restaurant'), ('museum', r'museum|hall of fame'), ('grandstand', r'stand\b|stands\b|bleacher')):
        if re.search(words, name, re.I):
            return use, 'inferred'
    return '', ''


class Place:
    """Metres east and north of one point."""
    def __init__(self, lat, lon):
        self.lat, self.lon, self.kx, self.ky = lat, lon, 111320 * math.cos(math.radians(lat)), 110540

    def xy(self, p):
        return (p['lon'] - self.lon) * self.kx, (p['lat'] - self.lat) * self.ky

    def ll(self, xy):
        return [round(self.lat + xy[1] / self.ky, 6), round(self.lon + xy[0] / self.kx, 6)]


def geometry(e, at):
    """An OpenStreetMap element as a shapely shape in metres: a closed way with an area's tags is an area."""
    if e['type'] == 'node':
        return Point(at.xy(e))
    t = e.get('tags', {})
    if e['type'] == 'relation':
        if t.get('type') != 'multipolygon':
            return None
        def rings(role):
            lines = [LineString([at.xy(p) for p in m['geometry'] if p]) for m in e.get('members', ())
                     if m.get('role', '') in role and len([p for p in m.get('geometry', ()) if p]) >= 2]
            return unary_union(list(polygonize(unary_union(lines)))) if lines else Polygon()
        g = rings(('outer', ''))
        return g.difference(rings(('inner',))) if not g.is_empty else None
    pts = [at.xy(p) for p in e.get('geometry', ()) if p]
    if len(pts) < 2:
        return None
    closed = len(pts) >= 4 and pts[0] == pts[-1]
    line_only = ('barrier' in t and t.get('area') != 'yes') or ('highway' in t and t.get('area') != 'yes') or t.get('waterway') in ('river', 'stream', 'ditch', 'drain', 'canal')
    if closed and not line_only:
        return make_valid(Polygon(pts))
    return LineString(pts)


def parts(g):
    """The areas, lines and points of a cut shape."""
    if g is None or g.is_empty:
        return []
    if hasattr(g, 'geoms'):
        return [p for x in g.geoms for p in parts(x)]
    return [g]


def course_at(elements, at):
    """The closed course nearest the point, for a raceway that is not in tracks.json: the way raceways.py finds one."""
    best = None
    ways = [e for e in elements if e['type'] == 'way']
    for group in raceways.groups(ways):
        cars = [w for w in group if not raceways.NOT_CAR.search(w.get('tags', {}).get('name', ''))]
        if not cars:
            continue
        try:
            a = curate.analyse(cars, at.lat, at.lon, oval=False)
        except (ValueError, IndexError):
            continue
        if a['mapped_mi'] * 1609.344 < raceways.MIN_LOOP_M:
            continue
        d = Polygon([((q[1] - at.lon) * at.kx, (q[0] - at.lat) * at.ky) for q in a['loop']]).distance(Point(0, 0))
        key = (round(d / 100), -a['mapped_mi'])
        if best is None or key < best[0]:
            best = key, a
    return best and best[1]['loop']


def build(track, cache, refresh=False):
    """The card of one track: track needs id, centre, and a course or loop when it is known."""
    tid, at = track['id'], Place(*track['centre'])
    key = {'charlotteroval': 'charlotte', 'indianapolisrc': 'indianapolis'}.get(tid, tid)
    ring = track.get('course') or track.get('loop')
    if not ring and track.get('kind') != 'street':  # an unknown raceway: find its course first
        dy, dx = SEARCH_M / at.ky, SEARCH_M / at.kx
        q = f'[out:json][timeout:90][bbox:{at.lat - dy:.5f},{at.lon - dx:.5f},{at.lat + dy:.5f},{at.lon + dx:.5f}];way[highway=raceway];out geom;'
        ring = course_at(overpass.ask(q, os.path.join(cache, key + '-raceway.json'), refresh)['elements'], at)
    if not ring and track.get('kind') != 'street':
        raise SystemExit(f'{tid}: no closed raceway within {SEARCH_M:.0f} m of {track["centre"]}')
    if ring:
        pts = [((p[1] - at.lon) * at.kx, (p[0] - at.lat) * at.ky) for p in ring]
        line = LineString(pts + pts[:1])
        field = make_valid(Polygon(pts)).buffer(0)
    else:  # a street circuit: OpenStreetMap does not hold its course
        x, y = at.xy(dict(lat=track['start'][0], lon=track['start'][1]))
        line, field = None, unary_union([Point(0, 0), Point(x, y)]).convex_hull.buffer(400)
    # Every track on one oval shares one request: the widest outline asked for is the venue's.
    outline = track.get('loop') and Polygon([((p[1] - at.lon) * at.kx, (p[0] - at.lat) * at.ky) for p in track['loop']]).buffer(0)
    venue = unary_union([g for g in (field, outline) if g]).buffer(VENUE_M)
    x0, y0, x1, y1 = venue.bounds
    (s, w), (n, e1) = at.ll((x0, y0)), at.ll((x1, y1))
    box = f'{math.floor(s * 500) / 500:.3f},{math.floor(w * 500) / 500:.3f},{math.ceil(n * 500) / 500:.3f},{math.ceil(e1 * 500) / 500:.3f}'
    data = overpass.ask(f'[out:json][timeout:90][bbox:{box}];nwr[~"^({KEYS})$"~"."];out geom;',
                        os.path.join(cache, f'{key}-features-{box}.json'), refresh)

    ways = [e for e in data['elements'] if e['type'] == 'way' and e.get('tags', {}).get('highway') == 'raceway' and len(e.get('geometry', ())) >= 2]
    feats, shapes = {k: [] for k in FACTS}, {}

    def add(kind, e, g, **extra):
        t = e.get('tags', {})
        for p in parts(g.intersection(venue) if g.is_valid else make_valid(g).intersection(venue)):
            shape_ = {'Polygon': 'area', 'LineString': 'line', 'LinearRing': 'line', 'Point': 'point'}[p.geom_type]
            if shape_ == 'area' and p.area < 4.0:
                continue
            p = p.simplify(0.5) if shape_ != 'point' else p
            c = p.exterior.coords if shape_ == 'area' else p.coords
            feats[kind].append(dict(id=e['type'][0] + str(e['id']), shape=shape_, g=[at.ll(q) for q in c], **{k: t[k] for k in KEEP if k in t}, **extra))
            shapes.setdefault(kind, []).append(p)

    # The raceway lines: on the course, the pit lane, or another layout.
    covered = on_surface = wide = 0.0
    names = {}
    surfaces = []
    for e in ways:
        t, g = e.get('tags', {}), LineString([at.xy(p) for p in e['geometry']])
        if not g.intersects(venue):
            continue
        share = g.intersection(line.buffer(8.0)).length / g.length if line else 0.0
        if re.search(r'\bpits?\b|pit ?lane|pit ?road', t.get('name', '') + ' ' + t.get('raceway', ''), re.I) and share < 0.8:
            add('pit_lane', e, g)
        elif share >= 0.5:
            add('course', e, g)
            covered += g.length
            if t.get('surface'):
                on_surface += g.length
                surfaces.append((t['surface'].split(':')[0], g.length))
            if t.get('width'):
                wide += g.length
        else:
            add('layouts', e, g)
    seen = set()
    for e in data['elements']:
        t = e.get('tags', {})
        if (e['type'], e['id']) in seen or t.get('highway') == 'raceway':
            continue
        seen.add((e['type'], e['id']))
        g = geometry(e, at)
        if g is None or g.is_empty or not g.intersects(venue):
            continue
        area = g.geom_type in ('Polygon', 'MultiPolygon')
        near = line is not None and g.distance(line) <= RUNOFF_M
        if t.get('building') in ('grandstand', 'bleachers', 'stadium') or t.get('leisure') == 'bleachers' or t.get('man_made') == 'grandstand':
            add('grandstands', e, g)
        elif 'building' in t and t['building'] != 'no':
            use, know = role_use(t)
            if use == 'grandstand':
                add('grandstands', e, g, know=know)
            else:
                add('buildings', e, g, **(dict(use=use, know=know) if use else {}))
        elif t.get('barrier') in ('fence', 'hedge', 'chain'):
            add('fences', e, g)
        elif t.get('barrier') in ('wall', 'guard_rail', 'jersey_barrier', 'retaining_wall', 'tyres', 'tire', 'tyre_wall', 'city_wall', 'block', 'debris', 'safety'):
            add('barriers', e, g)
        elif t.get('amenity') in ('parking', 'parking_space'):
            add('parking', e, g)
        elif t.get('tourism') in ('camp_site', 'caravan_site', 'camp_pitch'):
            add('camping', e, g)
        elif t.get('tower:type') == 'lighting' or t.get('man_made') in ('mast', 'tower', 'floodlight') and 'light' in json.dumps(t):
            add('light_towers', e, g)
        elif t.get('highway') == 'street_lamp':
            add('street_lamps', e, g)
        elif t.get('natural') == 'water' or t.get('waterway') or t.get('landuse') in ('basin', 'reservoir') or t.get('natural') == 'wetland':
            if t.get('tunnel') != 'culvert':
                add('water', e, g)
        elif area and (t.get('natural') in ('sand', 'shingle') or t.get('surface') in LOOSE) and near and not any(k in t for k in ('golf', 'sport', 'tourism', 'leisure', 'highway')):
            add('gravel', e, g)
        elif t.get('area:highway') == 'kerb' or t.get('barrier') == 'kerb':
            add('kerbs', e, g)
        elif t.get('area:highway') == 'raceway' and not t.get('surface:colour'):
            add('track_area', e, g)  # the outline of the racing surface itself: its true width
        elif re.search(r'pit (stall|box)', t.get('description', '') + ' ' + t.get('name', ''), re.I):
            add('pit_stalls', e, g)
        elif area and near and (t.get('surface') in PAVED or t.get('area:highway') == 'raceway') and not any(k in t for k in ('leisure', 'highway', 'aeroway')):
            add('paved_runoff', e, g)  # a painted or paved area beside the course that is nothing else
        elif t.get('landuse') in ('grass', 'meadow', 'village_green') or t.get('natural') in ('grassland',) or t.get('surface') == 'grass' and area:
            add('grass', e, g)
        elif t.get('natural') in ('wood', 'scrub', 'tree_row', 'tree') or t.get('landuse') == 'forest':
            add('woods', e, g)
        elif 'highway' in t and e['type'] == 'way':
            if t.get('tunnel') in ('yes', 'building_passage'):
                # A tunnel of this venue passes under the track or the ground inside it.
                if g.intersects(field.buffer(60.0)):
                    add('tunnels', e, g)
            elif t.get('bridge') and t['bridge'] != 'no':
                if g.intersects(field.buffer(60.0)):
                    add('bridges', e, g)
            elif t['highway'] in ('service', 'track', 'unclassified', 'pedestrian') and g.intersects(field):
                add('paddock_roads', e, g)
    for e in ways:  # a raceway on a bridge (Suzuka-like) or in a tunnel is one too
        t = e.get('tags', {})
        g = LineString([at.xy(p) for p in e['geometry']])
        for k, kind in (('bridge', 'bridges'), ('tunnel', 'tunnels')):
            if t.get(k) not in (None, 'no') and g.intersects(venue):
                add(kind, e, g)

    def fact(kind, know='mapped', source=OSM, **extra):
        n = len({f['id'] for f in feats[kind]})
        return dict(know=know if n else 'missing', **(dict(source=source, count=n) if n else {}), **extra)

    facts = {k: fact(k) for k in FACTS}
    if line:
        facts['course'] = dict(know='mapped', source=OSM, count=facts['course'].get('count', 0), length_mi=round(line.length / 1609.344, 3))
        if track.get('length_mi') and not track.get('auto'):
            facts['course']['published_mi'] = track['length_mi']
    course = [e for e in ways if any(f['id'] == f'w{e["id"]}' for f in feats['course'])]
    oneway = sum(1 for e in course if e.get('tags', {}).get('oneway') in ('yes', '1', '-1'))
    if course:
        facts['direction'] = (dict(know='mapped', source=OSM, share=round(oneway / len(course), 2)) if oneway else
                              dict(know='inferred', source='rule: US ovals run counter-clockwise') if track.get('kind') == 'oval' else dict(know='missing'))
    else:
        facts['direction'] = dict(know='missing')
    kinds = {}
    for name, m in surfaces:
        kinds[name] = kinds.get(name, 0.0) + m
    if kinds:
        facts['surface'] = dict(know='mapped', source=OSM, share=round(min(1.0, on_surface / max(covered, 1.0)), 2),
                                kinds={k: round(v / sum(kinds.values()), 3) for k, v in sorted(kinds.items(), key=lambda x: -x[1])})
    elif track.get('surface'):
        facts['surface'] = dict(know='published', source=track['sources'][-1], kinds={track['surface']: 1.0})
    if track.get('surface') and kinds and track['surface'] not in kinds:
        facts['surface']['conflict'] = f"published as {track['surface']}"
    hard = {('concrete' if k.startswith('concrete') else 'asphalt') for k in kinds if k != 'paved'}
    facts['surface_change'] = dict(know='mapped', source=OSM) if len(hard) > 1 else dict(know='missing')
    facts['width'] = (dict(know='mapped', source=OSM, share=round(wide / max(covered, 1.0), 2)) if wide else
                      dict(know='published', source=track['sources'][1], metres=track['width_m']) if tid in curate.PUBLISHED_WIDTH_M else
                      dict(know='inferred', source='typical width by kind (estimate)', metres=track['width_m']) if track.get('width_m') else dict(know='missing'))
    if 'bank_profile' in track:
        facts['banking'] = dict(know='measured', source='USGS 3DEP along the lap (data/tracks/tracks.json bank_profile)')
    elif 'bank_turn_deg' in track:
        facts['banking'] = dict(know='published', source=track['sources'][-1], turns=track['bank_turn_deg'], front=track['bank_front_deg'], back=track['bank_back_deg'])
    else:
        facts['banking'] = dict(know='missing')
    used = [f for f in feats['buildings'] if f.get('use')]
    uses = {}
    for f in used:
        uses[f['use']] = uses.get(f['use'], 0) + 1
    facts['building_use'] = (dict(know='mapped' if any(f['know'] == 'mapped' for f in used) else 'inferred', source=OSM, count=len(used), of=len(feats['buildings']),
                                  uses=dict(sorted(uses.items(), key=lambda x: -x[1]))) if used else dict(know='missing'))
    for k in ('gravel', 'paved_runoff'):  # the tag says what the ground is; that it is run-off is our rule
        if feats[k]:
            facts[k].update(know='inferred', source=OSM + f'; rule: within {RUNOFF_M:.0f} m of the course')
    for k in ('grandstands', 'buildings', 'gravel', 'paved_runoff', 'grass', 'woods', 'parking', 'camping', 'water'):
        a = sum(p.area for p in shapes.get(k, []) if p.geom_type == 'Polygon')
        if a:
            facts[k]['area_m2'] = round(a)
    for k in ('barriers', 'fences', 'pit_lane'):
        m = sum(p.length if p.geom_type != 'Polygon' else p.exterior.length for p in shapes.get(k, []))
        if m:
            facts[k]['length_m'] = round(m)
    if line and shapes.get('tunnels'):
        facts['tunnels']['under_course'] = sum(1 for p in shapes['tunnels'] if p.intersects(line))
    # How much of the course has a mapped wall or fence beside it: "some wall is mapped" is not enough to build from.
    if line:
        for k in ('barriers', 'fences'):
            if shapes.get(k):
                facts[k]['beside_course'] = round(line.intersection(unary_union(shapes[k]).buffer(30.0)).length / line.length, 2)
    facts['races'] = races(tid)
    return dict(id=tid, made='scripts/tracks/card.py', licence='(c) OpenStreetMap contributors, ODbL 1.0', osm_date=data.get('osm3s', {}).get('timestamp_osm_base', '')[:10],
                centre=track['centre'], course=ring or [], facts=facts, features={k: v for k, v in feats.items() if v})


def races(tid):
    """The real races at the track by series (data/racing/events.json, each with its source): race lengths for the game."""
    path = os.path.join(ROOT, 'data', 'racing', 'events.json')
    events = json.load(open(path, encoding='utf-8'))['tracks'].get(tid, []) if os.path.exists(path) else []
    keep = ('series', 'event', 'year', 'laps', 'miles', 'km', 'hours', 'stage_ends', 'last_held', 'source', 'stage_source')
    rows = [{k: e[k] for k in keep if k in e} for e in events]
    return dict(know='published', source='data/racing/events.json', events=rows) if rows else dict(know='missing')


def table(cards):
    """The coverage table as Markdown: at how many tracks each fact is known, and how."""
    rows = ['| Fact | Any source | Measured | Mapped | Published | Inferred | Missing |', '|---|---|---|---|---|---|---|']
    for k in FACTS:
        c = [card['facts'][k]['know'] for card in cards]
        rows.append(f"| {k.replace('_', ' ')} | {len(c) - c.count('missing')} | " + ' | '.join(str(c.count(x)) for x in ('measured', 'mapped', 'published', 'inferred', 'missing')) + ' |')
    walled = sum(max(card['facts'][k].get('beside_course', 0) for k in ('barriers', 'fences')) >= 0.8 for card in cards)
    return '\n'.join(rows) + f'\n\nA mapped wall or fence runs beside at least 80 % of the course at {walled} of {len(cards)}.'


def write(card, path):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(card, f, ensure_ascii=False, separators=(',', ':'))
        f.write('\n')


def main():
    a = argparse.ArgumentParser()
    a.add_argument('cache')
    a.add_argument('ids', nargs='*')
    a.add_argument('--at', help='lat,lon of any raceway')
    a.add_argument('--out', help='the card file for --at')
    a.add_argument('--refresh', action='store_true', help='ask the map again')
    a.add_argument('--table', action='store_true', help='print the coverage of the cards already made')
    a.add_argument('--races', action='store_true', help='only put data/racing/events.json into the cards already made (no map requests)')
    o = a.parse_args()
    if o.at:
        lat, lon = map(float, o.at.split(','))
        write(build(dict(id=f'at{lat:.4f}_{lon:.4f}', centre=[lat, lon], kind='road', sources=[OSM]), o.cache, o.refresh), o.out or 'card.json')
        return
    tracks = json.load(open(os.path.join(ROOT, 'data', 'tracks', 'tracks.json'), encoding='utf-8'))['tracks']
    unknown = set(o.ids) - {t['id'] for t in tracks}
    if unknown:
        raise SystemExit(f'not in tracks.json: {", ".join(sorted(unknown))}')
    if o.races:
        for t in tracks:
            p = os.path.join(OUT, t['id'] + '.json')
            if (not o.ids or t['id'] in o.ids) and os.path.exists(p):
                card = json.load(open(p, encoding='utf-8'))
                card['facts']['races'] = races(t['id'])
                write(card, p)
                print(t['id'], len(card['facts']['races'].get('events', [])), 'races', flush=True)
        return
    if not o.table:
        for t in tracks:
            if o.ids and t['id'] not in o.ids:
                continue
            try:
                card = build(t, o.cache, o.refresh)
            except overpass.Busy as e:  # the others may be in the cache: run again later for this one
                print(f"{t['id']}: {e}", flush=True)
                continue
            write(card, os.path.join(OUT, t['id'] + '.json'))
            print(t['id'], ' '.join(f"{k}:{v.get('count', v['know'])}" for k, v in card['facts'].items() if v['know'] != 'missing'), flush=True)
    cards = [json.load(open(p, encoding='utf-8')) for t in tracks if os.path.exists(p := os.path.join(OUT, t['id'] + '.json'))]
    print(f'\n{len(cards)} cards\n' + table(cards))


if __name__ == '__main__':
    main()
