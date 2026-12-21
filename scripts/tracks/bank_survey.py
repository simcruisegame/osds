"""Measures each race track's cross-slope from USGS 3DEP 1 m lidar (public domain).

Every 10 m along the driven line (an oval's loop, a road course's course, each moved onto the
nearest detailed OpenStreetMap raceway way of data/tracks/cards), 9 ground heights at -4..+4 m
across the line from the 3DEP ImageServer's getSamples (bilinear), a least-squares slope and its
fit error. Writes Saved/BankSurvey/<id>.csv (25 heights at -12..+12 m are fetched):
  s_m, lat, lon, rise_right_deg (the right side, facing the racing direction, higher: +),
  curvature (1/m, + turning left), bank_deg (+ the outside of the bend higher; an oval's outside
  for an oval), fit_rms_m, steep_bank_deg / steep_at_m (the steepest clean 9 m window within 8 m of
  the line, and its offset), dataset, acquired (yyyymmdd).
Run: python scripts/tracks/bank_survey.py [id ...]   (network; cached per track)
"""
import json, math, os, sys, time, urllib.parse, urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'Saved', 'BankSurvey')
URL = 'https://elevation.nationalmap.gov/arcgis/rest/services/3DEPElevation/ImageServer/getSamples'
STEP, HALF, WIDE, SNAP = 10.0, 4, 12, 15.0


def local(lat0, lon0):
    kx, ky = 111320.0 * math.cos(math.radians(lat0)), 110540.0
    return (lambda lat, lon: ((lon - lon0) * kx, (lat - lat0) * ky)), (lambda x, y: (lat0 + y / ky, lon0 + x / kx))


def closest(p, a, b):
    ax, ay = a; bx, by = b
    dx, dy = bx - ax, by - ay
    L2 = dx * dx + dy * dy
    t = 0.0 if L2 < 1e-9 else max(0.0, min(1.0, ((p[0] - ax) * dx + (p[1] - ay) * dy) / L2))
    return (ax + dx * t, ay + dy * t), (dx, dy)


def samples(points):
    """Heights at (lon, lat) points, 500 a request; (value or None, dataset, acquired)."""
    out = []
    for i in range(0, len(points), 500):
        chunk = points[i:i + 500]
        q = urllib.parse.urlencode({'geometry': json.dumps({'points': [[lo, la] for la, lo in chunk], 'spatialReference': {'wkid': 4326}}),
                                    'geometryType': 'esriGeometryMultipoint', 'returnFirstValueOnly': 'true',
                                    'interpolation': 'RSP_BilinearInterpolation', 'outFields': 'Name,StartDate', 'f': 'json'})
        for attempt in range(4):
            try:
                r = json.load(urllib.request.urlopen(urllib.request.Request(URL, data=q.encode(), headers={'User-Agent': 'osds-bank-survey'}), timeout=120))
                break
            except Exception as e:
                if attempt == 3: raise
                time.sleep(5 * (attempt + 1))
        got = {s['locationId']: s for s in r.get('samples', [])}
        for j in range(len(chunk)):
            s = got.get(j)
            try:
                v = float(s['value']) if s else None
            except (TypeError, ValueError):
                v = None
            a = (s or {}).get('attributes', {}) or {}
            out.append((v, a.get('Name', ''), str(a.get('StartDate', ''))))
    return out


def fit(z):
    h = len(z) // 2
    offs = list(range(-h, h + 1))
    c = sum(z) / len(z)
    slope = sum(o * zz for o, zz in zip(offs, z)) / sum(o * o for o in offs)
    rms = math.sqrt(sum((zz - c - slope * o) ** 2 for o, zz in zip(offs, z)) / len(z))
    return slope, rms


def survey(t, card):
    line = [(p[0], p[1]) for p in (t.get('course') or t.get('loop'))]
    lat0, lon0 = line[0]
    xy, ll = local(lat0, lon0)
    pts = [xy(*p) for p in line]
    if math.dist(pts[0], pts[-1]) > 1.0: pts.append(pts[0])
    # Detailed ways: the card's course lines (pit lanes left out).
    detail = []
    for f in (card or {}).get('features', {}).get('course', []):
        g = [xy(a, b) for a, b in f['g']]
        detail += list(zip(g, g[1:]))
    area = sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(pts, pts[1:]))
    sites, s, carry = [], 0.0, 0.0
    for a, b in zip(pts, pts[1:]):
        L = math.dist(a, b)
        d = carry
        while d < L:
            p = (a[0] + (b[0] - a[0]) * d / L, a[1] + (b[1] - a[1]) * d / L)
            sites.append((s + d, p, ((b[0] - a[0]) / L, (b[1] - a[1]) / L)))
            d += STEP
        carry = d - L
        s += L
    rows, pts_ll = [], []
    for s, p, tan in sites:
        q, dirn = p, tan
        if detail:
            best = min((closest(p, a, b) for a, b in detail), key=lambda c: math.dist(c[0], p))
            if math.dist(best[0], p) <= SNAP:
                q = best[0]
                n = math.hypot(*best[1])
                dd = (best[1][0] / n, best[1][1] / n)
                dirn = dd if dd[0] * tan[0] + dd[1] * tan[1] >= 0 else (-dd[0], -dd[1])
        right = (dirn[1], -dirn[0])
        rows.append([s, q, dirn, right])
        for o in range(-WIDE, WIDE + 1):
            pts_ll.append(ll(q[0] + right[0] * o, q[1] + right[1] * o))
    vals = samples(pts_ll)
    n = 2 * WIDE + 1
    out = []
    heads = [math.atan2(r[2][1], r[2][0]) for r in rows]
    for i, (s, q, dirn, right) in enumerate(rows):
        wide = vals[i * n:(i + 1) * n]
        v = wide[WIDE - HALF:WIDE + HALF + 1]
        z = [x[0] for x in v]
        if any(x is None or x < -100 for x in z): continue
        slope, rms = fit(z)
        # The steepest clean 9 m window within 8 m of the line: the line can lie on the flatter bottom
        # of a banking, and the published figure is the banking's own.
        zw = [x[0] for x in wide]
        windows = []
        for c0 in range(WIDE - 8, WIDE + 9):
            seg = zw[c0 - HALF:c0 + HALF + 1]
            if len(seg) == 2 * HALF + 1 and all(x is not None and x > -100 for x in seg):
                sl, rm = fit(seg)
                if rm <= 0.08: windows.append((sl, c0 - WIDE))
        j0, j1 = max(0, i - 2), min(len(rows) - 1, i + 2)
        dh = math.atan2(math.sin(heads[j1] - heads[j0]), math.cos(heads[j1] - heads[j0]))
        curv = dh / max(rows[j1][0] - rows[j0][0], 1.0)
        rise_right = math.degrees(math.atan(slope))
        if t['kind'] == 'oval':
            # The loop runs counter-clockwise on the map: its outside is on the right.
            bank = rise_right if area > 0 else -rise_right
        else:
            bank = rise_right if curv > 0 else -rise_right  # turning left, the outside is the right
        sign = (1 if area > 0 else -1) if t['kind'] == 'oval' else (1 if curv > 0 else -1)
        steep = max(windows, key=lambda w: sign * w[0]) if windows else None
        steep_bank = round(sign * math.degrees(math.atan(steep[0])), 2) if steep else ''
        steep_at = steep[1] if steep else ''
        lat, lon = ll(*q)
        out.append([round(s, 1), round(lat, 7), round(lon, 7), round(rise_right, 2), round(curv, 5), round(bank, 2), round(rms, 3), steep_bank, steep_at, v[HALF][1], v[HALF][2]])
    return out


def one(t):
    path = os.path.join(OUT, t['id'] + '.csv')
    cp = os.path.join(ROOT, 'data', 'tracks', 'cards', t['id'] + '.json')
    card = json.load(open(cp, encoding='utf-8')) if os.path.exists(cp) else None
    rows = survey(t, card)
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('s_m,lat,lon,rise_right_deg,curvature,bank_deg,fit_rms_m,steep_bank_deg,steep_at_m,dataset,acquired\n')
        for r in rows: f.write(','.join(str(x) for x in r) + '\n')
    print(t['id'], len(rows), 'sites', flush=True)


def main():
    from concurrent.futures import ThreadPoolExecutor
    doc = json.load(open(os.path.join(ROOT, 'data', 'tracks', 'tracks.json'), encoding='utf-8'))
    os.makedirs(OUT, exist_ok=True)
    want = set(sys.argv[1:])
    todo = [t for t in doc['tracks'] if (t['id'] in want if want else not os.path.exists(os.path.join(OUT, t['id'] + '.csv')))
            and (t.get('course') or t.get('loop'))]  # without ids: the tracks not surveyed yet
    with ThreadPoolExecutor(4) as pool:  # four requests at a time to the public service
        for f in [pool.submit(one, t) for t in todo]: f.result()


if __name__ == '__main__':
    main()
