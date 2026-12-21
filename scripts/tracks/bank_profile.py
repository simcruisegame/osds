"""A road course's measured cross-slope, from the lidar survey into tracks.json.

Reads Saved/BankSurvey/<id>.csv (scripts/tracks/bank_survey.py: USGS 3DEP lidar, a site every 10 m along the
curated course) and writes "cross_profile" on each road and street course: the rise of the right side,
facing along the course, in degrees, every spacing_m from the course's first point, over length_m.
OsdsRoadNetwork banks the course's racing ribbons by it. Oval tracks keep their published banking.

  python scripts/tracks/bank_profile.py [ids...]
"""
import csv, json, math, os, statistics, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SURVEY = os.path.join(ROOT, 'Saved', 'BankSurvey')
TRACKS = os.path.join(ROOT, 'data', 'tracks', 'tracks.json')
STEP = 10.0
CLEAN_RMS = 0.15   # m: a ±4 m fit rougher than this is a kerb, wall, tree or bridge, not the surface (estimate)
MAX_DEG = 12.0     # past any road course's corner camber the lidar is on something else (estimate)


def profile(rows, length):
    n = max(1, round(length / STEP))
    vals = [None] * n
    for r in rows:
        i = round(float(r['s_m']) / STEP)
        if 0 <= i < n and float(r['fit_rms_m']) <= CLEAN_RMS and abs(float(r['rise_right_deg'])) <= MAX_DEG:
            vals[i] = float(r['rise_right_deg'])
    known = [i for i, v in enumerate(vals) if v is not None]
    if len(known) < 0.6 * n:
        return None
    # Gaps: linear between the clean sites round the lap.
    for i in range(n):
        if vals[i] is not None: continue
        a = max((k for k in known if k < i), default=known[-1] - n)
        b = min((k for k in known if k > i), default=known[0] + n)
        t = (i - a) / (b - a)
        vals[i] = vals[a % n] * (1 - t) + vals[b % n] * t
    # A median of 5 (lidar spikes), then a 3-site mean: the camber changes over tens of metres.
    med = [statistics.median(vals[(i + d) % n] for d in range(-2, 3)) for i in range(n)]
    return [round(sum(med[(i + d) % n] for d in (-1, 0, 1)) / 3, 2) for i in range(n)]


def main():
    want = set(sys.argv[1:])
    with open(TRACKS, encoding='utf-8') as f:
        doc = json.load(f)
    for t in doc['tracks']:
        # A course on an oval's own banking (a roval) takes the oval's published figures there instead.
        if t['kind'] == 'oval' or t['id'] in ('charlotteroval', 'indianapolisrc') or (want and t['id'] not in want) or not t.get('course'):
            continue
        path = os.path.join(SURVEY, t['id'] + '.csv')
        if not os.path.exists(path):
            print(f"{t['id']:15} no survey"); continue
        rows = list(csv.DictReader(open(path, encoding='utf-8')))
        c = t['course']
        lat0 = math.radians(c[0][0])
        seg = lambda a, b: math.hypot((b[0] - a[0]) * 111320.0, (b[1] - a[1]) * 111320.0 * math.cos(lat0))
        length = sum(seg(a, b) for a, b in zip(c, c[1:])) + (seg(c[-1], c[0]) if seg(c[-1], c[0]) > 1.0 else 0.0)
        p = profile(rows, length)
        if not p:
            print(f"{t['id']:15} too few clean sites"); t.pop('cross_profile', None); continue
        ds = sorted({r['dataset'] + ' (' + r['acquired'][:4] + ')' for r in rows})
        t['cross_profile'] = dict(spacing_m=STEP, length_m=round(length, 1), rise_right_deg=p,
                                  source='USGS 3DEP lidar DEM ' + ', '.join(ds) + ', sampled ' + time.strftime('%Y-%m-%d') +
                                         ' (scripts/tracks/bank_survey.py, bank_profile.py)')
        a = [abs(x) for x in p]
        print(f"{t['id']:15} {len(p)} sites, median |camber| {statistics.median(a):.1f} deg, max {max(a):.1f} deg, {ds[0]}")
    with open(TRACKS, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(doc, f, indent=1, ensure_ascii=False)
        f.write('\n')


if __name__ == '__main__':
    main()
