"""Saved map data as zoom-16 tiles in metres, the way the game sees them. Reads the map cache, never writes to it.

Buildings and mapped fences: Overture Maps (kept pieces of its archives, zoom 14 and 13). Roads, water, places: the
OpenStreetMap vector tiles (zoom 14). A building belongs to the tile that holds its area centroid.
"""
import collections, json, math, os
import numpy as np
import mvt

WORLD_M = 40075016.686 / 65536  # a zoom-16 tile at the equator, 611.496 m
# helper/road-widths.mjs: the two-way reference width of each class, metres
ROAD_W = {'motorway': 19, 'trunk': 16, 'primary': 12, 'secondary': 11, 'tertiary': 10, 'minor': 8, 'service': 4.6, 'track': 3, 'raceway': 12}
SHOULDER = {'motorway': 4.2, 'trunk': 3.3, 'primary': 2.4, 'secondary': 2.1, 'tertiary': 1.8}
TRADE = set('lodging hotel motel hostel guest_house bar nightclub pub cinema theatre restaurant cafe fast_food ice_cream bakery shop clothing_store grocery supermarket convenience pharmacy bank alcohol_shop hairdresser beer laundry'.split())
# OsdsPlaceGraph.cpp PoiFact, for the kinds that stop the house recipe
NOT_HOME = TRADE | set('apartment bicycle_rental bicycle car art_gallery office school college university library museum town_hall post post_office police fire_station place_of_worship'.split())
LINES = {'fence': 'fence', 'wall': 'wall', 'retaining_wall': 'wall', 'hedge': 'hedge'}


def area_centroid(r):
    x, y = r[:, 0], r[:, 1]
    # about the first corner, so that far-off numbers do not eat the digits
    ox, oy = x[0], y[0]
    x, y = x - ox, y - oy
    c = x * np.roll(y, -1) - np.roll(x, -1) * y
    a = c.sum() / 2
    if abs(a) < 1e-6:
        return 0.0, (x.mean() + ox, y.mean() + oy)
    return abs(a), (float(((x + np.roll(x, -1)) * c).sum() / (6 * a)) + ox, float(((y + np.roll(y, -1)) * c).sum() / (6 * a)) + oy)


def inside(ring, p):
    x, y = ring[:, 0], ring[:, 1]
    x2, y2 = np.roll(x, -1), np.roll(y, -1)
    hit = (y > p[1]) != (y2 > p[1])
    with np.errstate(divide='ignore', invalid='ignore'):
        return bool((hit & (p[0] < (x2 - x) * (p[1] - y) / (y2 - y) + x)).sum() % 2)


def to_ring(points, side, sx, sy):
    r = [(p[0] * side - sx, p[1] * side - sy) for p in points]
    if len(r) > 1 and r[0] == r[-1]:
        r.pop()
    keep = [p for i, p in enumerate(r) if p != r[i - 1]]
    return np.array(keep if len(keep) >= 3 else r, float)


def road_width(p):
    c = p.get('class')
    w = ROAD_W.get(c)
    if w and c in SHOULDER and (p.get('oneway') or p.get('ramp')):
        w = min(w, 5.4 if p.get('ramp') else 2 * 3.6 + SHOULDER[c])
    return w


def blank(x, y):
    lat, lon = mvt.lat_lon(16, x + .5, y + .5)
    return {'x': x, 'y': y, 'lat': lat, 'lon': lon, 'side': WORLD_M * math.cos(math.radians(lat)), 'b': [], 'roads': [], 'water': [], 'lines': [], 'pois': [], 'retail': [], 'has_v': False, 'has_base': False}


def load(want=None, verbose=False):
    """{(x, y): tile} for each zoom-16 tile whose buildings were kept."""
    ov, base = mvt.archive('ov-'), mvt.archive('ov-base-')
    out = {}
    for n, ((z, X, Y), name) in enumerate(sorted(ov.items())):
        if z != 14:
            continue
        T = {(X * 4 + i, Y * 4 + j): blank(X * 4 + i, Y * 4 + j) for i in range(4) for j in range(4)}
        extent, rows = mvt.layers(mvt.slurp(name), {'building'}).get('building', (4096, []))
        seen = set()
        for kind, p, parts in rows:
            if kind != 3 or not parts or p.get('is_underground') or p['id'] in seen or len(parts[0]) < 3:
                continue
            u = np.array(parts[0], float) * 4 / extent
            _, c = area_centroid(u)
            i, j = math.floor(c[0]), math.floor(c[1])
            if not (0 <= i < 4 and 0 <= j < 4):
                continue
            seen.add(p['id'])
            t = T[X * 4 + i, Y * 4 + j]
            ring = to_ring([(q[0] - i, q[1] - j) for q in u.tolist()], t['side'], 0, 0)
            if len(ring) < 3:
                continue
            a, c = area_centroid(ring)
            src = {s.get('property', ''): s.get('dataset') for s in json.loads(p.get('sources') or '[]')}
            t['b'].append({'ring': ring, 'area': a, 'c': c, 'minh': float(p.get('min_height') or 0), 'h': float(p.get('height') or 0),
                           'floors': int(p.get('num_floors') or 0), 'cls': p.get('class'), 'sub': p.get('subtype'), 'roof': p.get('roof_shape'),
                           'osm': src.get('') == 'OpenStreetMap', 'poi': False})
        v = os.path.join(mvt.CACHE, 'v-%d-%d' % (X, Y))
        if os.path.exists(v):
            V = mvt.layers(mvt.slurp('v-%d-%d' % (X, Y)), {'transportation', 'water', 'poi', 'landuse'})
            for (x, y), t in T.items():
                i, j, s = x - X * 4, y - Y * 4, t['side']
                t['has_v'] = True
                def place(layer):
                    e, rows = V.get(layer, (4096, []))
                    for kind, p, parts in rows:
                        yield kind, p, [np.array(q, float) * 4 / e - (i, j) for q in parts]
                near = lambda q, m=.08: q[:, 0].max() > -m and q[:, 1].max() > -m and q[:, 0].min() < 1 + m and q[:, 1].min() < 1 + m
                for kind, p, parts in place('transportation'):
                    if kind == 2 and road_width(p) and p.get('brunnel') != 'tunnel':
                        t['roads'] += [(p['class'], road_width(p) / 2, int(p['class'] == 'service'), q * s) for q in parts if len(q) > 1 and near(q)]
                for kind, p, parts in place('water'):
                    if kind == 3:
                        t['water'] += [q * s for q in parts if len(q) > 2 and near(q)]
                for kind, p, parts in place('poi'):
                    if kind == 1:
                        t['pois'] += [(p.get('class'), p.get('subclass'), tuple(q[0] * s)) for q in parts if near(q, 0)]
                for kind, p, parts in place('landuse'):
                    if kind == 3 and p.get('class') == 'retail':
                        t['retail'] += [q * s for q in parts if len(q) > 2 and near(q)]
        b = base.get((13, X // 2, Y // 2))
        if b:
            B = mvt.layers(mvt.slurp(b), {'infrastructure', 'land'})
            for (x, y), t in T.items():
                t['has_base'] = True
                i, j = x - X // 2 * 8, y - Y // 2 * 8
                for e, rows in B.values():
                    for kind, p, parts in rows:
                        k = LINES.get(p.get('class'))
                        if k:
                            for q in parts:
                                q = np.array(q, float) * 8 / e - (i, j)
                                if len(q) > 1 and q[:, 0].max() > 0 and q[:, 1].max() > 0 and q[:, 0].min() < 1 and q[:, 1].min() < 1:
                                    t['lines'].append((k, q * t['side']))
        for k, t in T.items():
            stop = [q for c, s, q in t['pois'] if c in NOT_HOME or s in NOT_HOME]
            for q in stop:  # OsdsPlaceGraph: the nearest building within 12 m; here the one it stands in, else the nearest centre within 12 m
                hit = [b for b in t['b'] if inside(b['ring'], q)]
                if not hit:
                    hit = sorted((math.dist(b['c'], q), n) for n, b in enumerate(t['b']))[:1]
                    hit = [t['b'][n] for d, n in hit if d < 12]
                for b in hit:
                    b['poi'] = True
            if t['b']:
                out[k] = t
    return out


def census_region(lat, lon):
    """The Census Bureau's four regions, by box: rough at the borders, right for the places in the cache."""
    if lon < -104.05 or (lon < -102.05 and lat > 37):
        return 'West'
    if lat > 40.5 and lon > -80.5 or lat > 39.72 and lon > -80.52:
        return 'Northeast'
    if lon < -80.52 and lat > 36.99 and (lon < -94.6 or lat > 39.0 or lon < -89.1 and lat > 36.5):
        return 'Midwest'
    return 'South'


def metros(tiles):
    """{tile key: group}: half-degree cells with buildings, touching ones (corners too) joined."""
    cell = {k: (round(t['lat'] * 2), round(t['lon'] * 2)) for k, t in tiles.items()}
    left, group = set(cell.values()), {}
    for c in sorted(left):
        if c in group:
            continue
        todo = [c]
        group[c] = c
        while todo:
            a = todo.pop()
            for d in ((i, j) for i in (-1, 0, 1) for j in (-1, 0, 1)):
                b = (a[0] + d[0], a[1] + d[1])
                if b in left and b not in group:
                    group[b] = c
                    todo.append(b)
    return {k: '%.1f,%.1f' % (group[c][0] / 2, group[c][1] / 2) for k, c in cell.items()}


def cached():
    """The loaded tiles, kept as a pickle in OSDS_SENSE_WORK (a scratch folder, never in git)."""
    import pickle
    work = os.environ['OSDS_SENSE_WORK']
    p = os.path.join(work, 'tiles.pkl')
    if not os.path.exists(p):
        with open(p, 'wb') as f:
            pickle.dump(load(), f)
    with open(p, 'rb') as f:
        return pickle.load(f)
