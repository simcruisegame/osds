"""Compares the lidar survey (scripts/tracks/bank_survey.py) with the published banking
(data/tracks/tracks.json) and the built banking (BUILT BANK lines of OSDS.Network.Tracks.BuiltBank
in the given automation logs). Prints a Markdown table.
Run: python scripts/tracks/bank_compare.py Saved/Logs/built-*.log > table.md
"""
import csv, json, math, os, re, statistics, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CLEAN_RMS = 0.15  # a fit worse than this is a wall, a kerb or a bridge in the window (estimate)


def med(v):
    return round(statistics.median(v), 1) if v else None


def p90(v):
    if not v: return None
    v = sorted(v)
    return round(v[min(len(v) - 1, int(0.9 * len(v)))], 1)


def fmt(v):
    return '-' if v is None else f'{v:.1f}'


def main():
    tracks = {t['id']: t for t in json.load(open(os.path.join(ROOT, 'data', 'tracks', 'tracks.json'), encoding='utf-8'))['tracks']}
    built = {}
    for path in sys.argv[1:]:
        for line in open(path, encoding='utf-8', errors='replace'):
            m = re.search(r'BUILT BANK (\w+) ([\d.]+) ([-\d.]+) ([-\d.]+) ([-\d.]+)', line)
            if m: built.setdefault(m[1], {})[float(m[2])] = float(m[5])
    print('| Track | Kind | Lidar (dataset, year) | Published turns / straights | Lidar turns / straights (turns: 90th percentile of the steepest 9 m near the line, median at the line in brackets; straights: median at the line) | Built turns / straights (median) | Worst corner: lidar vs built | Sites off > 1.5 deg | Note |')
    print('|---|---|---|---|---|---|---|---|---|')
    for tid, t in tracks.items():
        path = os.path.join(ROOT, 'Saved', 'BankSurvey', tid + '.csv')
        if not os.path.exists(path):
            print(f"| {t['name']} | {t['kind']} | - | - | - | - | - | - | no driven line to survey |"); continue
        rows = [r for r in csv.DictReader(open(path, encoding='utf-8'))]
        clean = [r for r in rows if float(r['fit_rms_m']) <= CLEAN_RMS]
        kmax = max((abs(float(r['curvature'])) for r in clean), default=0) or 1
        turn = lambda r: abs(float(r['curvature'])) >= 0.6 * kmax if t['kind'] == 'oval' else abs(float(r['curvature'])) >= 1 / 150
        straight = lambda r: abs(float(r['curvature'])) <= 0.15 * kmax if t['kind'] == 'oval' else False
        # The sign of a road course's bank: + the outside of the bend higher.
        # The steepest clean 9 m window near the line (the line can lie on the banking's flatter bottom).
        sb = lambda r: float(r['steep_bank_deg']) if r.get('steep_bank_deg') not in (None, '') else float(r['bank_deg'])
        # A turn's own figure: the 90th percentile of its sites (entry and exit are still easing in).
        lt = p90([sb(r) for r in clean if turn(r)])
        # Front and back straights: within a quarter lap of bank_at (or the start/finish line), as OsdsTracks reads the figures.
        lap = float(rows[-1]['s_m']) if rows else 1.0
        sla, slo = t.get('bank_at', t['start'])
        s0 = float(min(rows, key=lambda r: (float(r['lat']) - sla) ** 2 + ((float(r['lon']) - slo) * math.cos(math.radians(sla))) ** 2)['s_m']) if rows else 0.0
        front = lambda r: min(abs(float(r['s_m']) - s0), lap - abs(float(r['s_m']) - s0)) < lap / 4
        lf = med([float(r['bank_deg']) for r in clean if straight(r) and front(r)]) if t['kind'] == 'oval' else None
        lb = med([float(r['bank_deg']) for r in clean if straight(r) and not front(r)]) if t['kind'] == 'oval' else None
        ls = None
        lt_line = med([float(r['bank_deg']) for r in clean if turn(r)])
        b = built.get(tid, {})
        def bb(r):
            v = b.get(float(r['s_m']))
            if v is None: return None
            if t['kind'] == 'oval':
                return v if float(r['bank_deg']) * float(r['rise_right_deg']) >= 0 else -v
            return v if float(r['curvature']) > 0 else -v
        bt = med([bb(r) for r in clean if turn(r) and bb(r) is not None])
        bs = med([bb(r) for r in clean if straight(r) and bb(r) is not None]) if t['kind'] == 'oval' else None
        # Corners: runs of turn sites; the worst median difference.
        worst, off, runs, cur = None, 0, [], []
        for r in clean:
            if turn(r): cur.append(r)
            elif cur: runs.append(cur); cur = []
        if cur: runs.append(cur)
        for run in runs:
            pairs = [(float(r['bank_deg']), bb(r)) for r in run if bb(r) is not None]
            if len(pairs) < 2: continue
            l, m = statistics.median(p[0] for p in pairs), statistics.median(p[1] for p in pairs)
            if worst is None or abs(l - m) > abs(worst[0] - worst[1]): worst = (l, m, float(run[len(run) // 2]['s_m']))
        off = sum(1 for r in clean if bb(r) is not None and abs(float(r['bank_deg']) - bb(r)) > 1.5)
        nb = sum(1 for r in clean if bb(r) is not None)
        pub = '-'
        if 'bank_turn_deg' in t:
            rng = t.get('bank_turn_range_deg')
            pub = (f"{rng[0]}-{rng[1]}" if rng else f"{t['bank_turn_deg']}") + f" / {t['bank_front_deg']} front, {t['bank_back_deg']} back"
        ds = statistics.mode([r['dataset'] for r in rows]) if rows else '-'
        yr = statistics.mode([r['acquired'][:4] for r in rows]) if rows else '-'
        w = '-' if worst is None else f"{worst[0]:.1f} vs {worst[1]:.1f} at {worst[2]:.0f} m"
        print(f"| {t['name']} | {t['kind']} | {ds} ({yr}) | {pub} | {fmt(lt)} ({fmt(lt_line)}) / {fmt(lf)} front, {fmt(lb)} back | {fmt(bt)} / {fmt(bs)} | {w} | {off} of {nb} | {len(clean)} of {len(rows)} sites clean |")


if __name__ == '__main__':
    main()
