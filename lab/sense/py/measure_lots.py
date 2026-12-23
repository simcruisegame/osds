"""Measures how US homes sit on the saved map: the gap to the next home, the room behind, the way to an alley.

Homes: 60 to 600 m2, a home use or none, on tiles with at least 8 of them (so farms do not speak for suburbs), at most
400 a metro group. Front: the nearest street (not a service road) within 45 m of the outline. All distances are from
outlines, along the frame of the lot rules (the shared contract, part 4). Only prints; laws.json is changed by hand.
"""
import collections, math
import numpy as np
import rows, tiles


def nearest(p, lines):
    """(distance, foot, direction) of the nearest segment."""
    best = (1e9, None, None)
    for q in lines:
        a, d = q[:-1], np.diff(q, axis=0)
        l2 = np.maximum((d * d).sum(1), 1e-9)
        u = np.clip(((p - a) * d).sum(1) / l2, 0, 1)
        f = a + d * u[:, None]
        r = np.hypot(*(f - p).T)
        i = int(r.argmin())
        if r[i] < best[0]:
            best = (float(r[i]), f[i], d[i] / math.sqrt(l2[i]))
    return best


def home(t, i, streets, alleys, R, area):
    """(side gaps, room behind, to the alley behind) of one home; None where nothing stands within reach."""
    side = t['side']
    c = np.array(t['b'][i]['c'])
    d, foot, along = nearest(c, streets)
    if d > 60:
        return None
    out = np.array([-along[1], along[0]])
    if (c - foot) @ out < 0:
        out = -out
    along = np.array([-out[1], out[0]])
    me = np.stack([(R[i] - c) @ along, (R[i] - c) @ out], 1)
    if (foot - c) @ out - me[:, 1].min() < -45 - 1e-9:
        return None
    lo, hi = me.min(0), me.max(0)
    gaps, back = [30.0, 30.0], 60.0
    for j, r in enumerate(R):
        if j == i or area[j] < 60 or t['b'][j]['minh'] > .5 or np.abs(r.mean(0) - c).max() > 110:
            continue
        q = np.stack([(r - c) @ along, (r - c) @ out], 1)
        a, b = q.min(0), q.max(0)
        if min(b[1], hi[1]) - max(a[1], lo[1]) > 1:  # beside the house
            if a[0] >= lo[0] + .5 * (hi[0] - lo[0]):
                gaps[1] = min(gaps[1], max(0, a[0] - hi[0]))
            elif b[0] <= hi[0] - .5 * (hi[0] - lo[0]):
                gaps[0] = min(gaps[0], max(0, lo[0] - b[0]))
        elif a[1] >= hi[1] - 1 and min(b[0], hi[0]) - max(a[0], lo[0]) > 1:
            back = min(back, max(0, a[1] - hi[1]))
    mid = c + out * hi[1]
    corner = [c + along * lo[0], c + along * hi[0]]
    for s, x in zip((-1, 1), range(2)):
        p = corner[x] + along * s * 30
        if gaps[x] >= 30 and not (0 <= p[0] <= side and 0 <= p[1] <= side):
            gaps[x] = None  # runs off the tile: not known
    p = mid + out * 60
    if back >= 60 and not (0 <= p[0] <= side and 0 <= p[1] <= side):
        back = None
    alley = None
    if alleys:
        d, foot, way = nearest(mid, alleys)
        if d < 45 and (foot - mid) @ out > 2 and abs(way @ along) > .8:
            alley = float((foot - mid) @ out)
    return gaps, back, alley


def main():
    T = tiles.cached()
    group = tiles.metros(T)
    by = collections.defaultdict(list)
    for k, t in T.items():
        if not t['has_v']:
            continue
        H = [i for i, b in enumerate(t['b']) if 60 <= b['area'] <= 600 and b['minh'] <= .5 and (b['cls'] in rows.HOME or b['cls'] is None and rows.says_home(b) or b['cls'] is None and 450 < b['area'] <= 600 and b['h'] <= 12.5 and not b['poi'])]
        if len(H) >= 8:
            by[group[k]] += [(k, i) for i in H]
    rng = np.random.default_rng(7)
    G, B, A, n = [collections.defaultdict(list) for _ in range(3)] + [collections.Counter()]
    for g, hs in by.items():
        pick = collections.defaultdict(list)
        for j in rng.permutation(len(hs))[:400]:
            pick[hs[j][0]].append(hs[j][1])
        for k, ids in pick.items():
            t = T[k]
            r = tiles.census_region(t['lat'], t['lon'])
            streets = [q for c, h, s, q in t['roads'] if not s and c not in ('track', 'motorway', 'raceway')]
            alleys = [q for c, h, s, q in t['roads'] if s]
            R, area = [b['ring'] for b in t['b']], [b['area'] for b in t['b']]
            if not streets:
                continue
            for i in ids:
                m = home(t, i, streets, alleys, R, area)
                if m:
                    n[r] += 1
                    G[r] += [x for x in m[0] if x is not None]
                    if m[1] is not None:
                        B[r].append(m[1])
                    if m[2] is not None:
                        A[r].append(m[2])
    for name, D, far in (('gap to the next building of 60 m2 or more beside (30 = none nearer)', G, 30), ('back wall to the next building behind (60 = none nearer)', B, 60), ('back wall to the middle of an alley behind', A, 1e9)):
        print(name)
        D['all'] = [x for r in list(D) for x in D[r]]
        for r in ('Northeast', 'Midwest', 'South', 'West', 'all'):
            v = np.array(D[r])
            if len(v):
                print('  %-10s homes %5d values %5d  p10 %5.1f  p25 %5.1f  p50 %5.1f  p75 %5.1f  p90 %5.1f | none near %.0f %%' % (r, n[r] if r != 'all' else sum(n.values()), len(v), *np.percentile(v, [10, 25, 50, 75, 90]), 100 * (v >= far).mean()))
    g = np.array(G['all'])
    h = np.histogram(g, [0, .4, .8, 1.2, 1.6, 2, 2.5, 3, 4, 5, 6, 8, 12, 20, 24, 30, 31])
    print('gap histogram', [('%.1f' % a, int(b)) for a, b in zip(h[1], h[0])])
    near = g[g < 30]
    print('half gap where there is a neighbour: p50 %.1f p75 %.1f p90 %.1f p95 %.1f' % tuple(np.percentile(near / 2, [50, 75, 90, 95])))
    b = np.array(B['all'])
    b = b[b < 60]
    print('half room behind where there is a building: p50 %.1f p75 %.1f p90 %.1f' % tuple(np.percentile(b / 2, [50, 75, 90])))


if __name__ == '__main__':
    main()
