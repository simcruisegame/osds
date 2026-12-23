"""The labelled rows for the two nets, with today's rule beside them. Written to OSDS_SENSE_WORK, never to git.

What the code needs and the rows lack, and what is assumed:
 - Height: Overture's (some are Microsoft estimates), used by the RULE only. None given counts as low, as the game's guess would.
 - A named place (shop, school ...) in the outline stops the house recipe, as in place-graph.json. Places come from the saved map.
 - The place graph's area facts from the local AI, dated neighbours and open records are not in the rows: left out.
 - A row's own tag is hidden from the rule for `use`; for `roof` a mapped home use counts, as it would in the game.
"""
import collections, json, math, os
import numpy as np
import features, tiles

HOME = set('house detached semidetached_house duplex bungalow terrace cabin farmhouse static_caravan'.split())
OUT = set('garage garages shed carport'.split())
UNSURE = {'residential'}  # says neither house nor apartments
PITCHED = set('gabled hipped pyramidal gambrel skillion half_hipped mansard saltbox'.split())
USE_FACT = {'house': .95, 'detached': .95, 'semidetached_house': .9}
CAP = 600


def recipe_house(b):
    """P(recipe:house) with the use hidden: noisy-or of the three size rules."""
    if b['h'] > 12.5 or b['poi']:
        return 0.0
    keep = 1.0
    if b['area'] < 150:
        keep *= .4
    elif b['area'] <= 2500:
        keep *= .65
    if 60 <= b['area'] <= 450:
        keep *= .4
    return 1 - keep


def says_home(b):
    return recipe_house(b) >= .5


def rule_use(b):
    """0 home, 1 outbuilding, 2 other: what the game treats it as today."""
    if b['area'] < 45 and b['h'] < 5:
        return 1
    return 0 if says_home(b) else 2


def pitched_chance(b, facts):
    """detail:pitched_roof of place-graph.json for this home; 0.85 where the graph says nothing."""
    r = recipe_house(b)
    r = 1 - (1 - r) * (1 - USE_FACT.get(b['cls'], 0))
    keep = 1 - .9 * r
    if b['h'] <= 12.5:
        keep *= (1 - .6 * facts.get('climate:humid_continental', 0)) * (1 - .7 * facts.get('climate:oceanic', 0))
    return 1 - keep if keep < 1 else .85


def in_town(t):
    """OsdsTileDetail.cpp InTown, as far as the rows allow: beside or in a shop, among tall buildings or trade places."""
    B, side = t['b'], t['side']
    C = np.array([b['c'] for b in B])
    shop = np.array([b['cls'] in ('retail', 'commercial', 'supermarket', 'hotel') for b in B])
    home = np.array([b['cls'] in ('house', 'detached', 'semidetached_house', 'duplex', 'bungalow') for b in B])
    trade = np.array([q for c, s, q in t['pois'] if c in tiles.TRADE] or np.zeros((0, 2)))
    tall = np.array([b['h'] >= 20 for b in B])
    out = []
    for i, b in enumerate(B):
        d = np.hypot(*(C - C[i]).T)
        d[i] = 1e9
        need_t = max(2, 3 * features.on_tile(C[i], 150, side)) - 1e-6
        need_s = max(2, 4 * features.on_tile(C[i], 50, side)) - 1e-6
        n_t, n_h = (tall & (d < 150)).sum(), (home & (d < 150)).sum()
        n_s = (np.hypot(*(trade - C[i]).T) < 50).sum() if len(trade) else 0
        yes = shop[i] or (n_t >= need_t and n_t > n_h) or (n_s >= need_s and n_s > (home & (d < 50)).sum())
        yes = yes or any(tiles.inside(r, C[i]) for r in t['retail'])
        out.append(bool(yes))
    return out


def label(b):
    c = b['cls']
    if c is None or c in UNSURE:
        return None
    return 0 if c in HOME else 1 if c in OUT else 2


def home_like(b):
    return b['cls'] in HOME or (b['cls'] is None and b['sub'] in (None, 'residential') and 60 <= b['area'] <= 450 and not b['poi'])


def make(T):
    from export_tiles import region_facts
    group = tiles.metros(T)
    raw = {'use': [], 'roof': []}
    for k, t in sorted(T.items()):
        facts = None
        for i, b in enumerate(t['b']):
            if b['minh'] > .5 or b['area'] < 4:
                continue
            y = label(b)
            if y is not None:
                raw['use'].append((k, i, y))
            if b['roof'] and home_like(b) and (b['roof'] == 'flat' or b['roof'] in PITCHED):
                raw['roof'].append((k, i, int(b['roof'] != 'flat')))
    out = {}
    for q, rs in raw.items():
        rng = np.random.default_rng(44)
        by = collections.defaultdict(list)
        for r in rs:
            by[group[r[0]], r[2]].append(r)
        rs = sorted(x for v in by.values() for x in (v if len(v) <= CAP else [v[i] for i in rng.permutation(len(v))[:CAP]]))
        per = collections.defaultdict(list)
        for n, (k, i, y) in enumerate(rs):
            per[k].append((n, i))
        X = np.zeros((len(rs), 13))
        A = {f: [None] * len(rs) for f in ('metro', 'region', 'rule', 'flag', 'chance', 'town', 'area')}
        for k, ni in per.items():
            t = T[k]
            X[[n for n, _ in ni]] = features.of_tile([b['ring'] for b in t['b']], [b['minh'] for b in t['b']], t['side'], [i for _, i in ni])
            town, facts = in_town(t), region_facts(t['lat'], t['lon'])
            for n, i in ni:
                b = t['b'][i]
                for f, v in (('metro', group[k]), ('region', tiles.census_region(t['lat'], t['lon'])), ('rule', rule_use(b)), ('flag', says_home(b)), ('chance', pitched_chance(b, facts)), ('town', town[i]), ('area', b['area'])):
                    A[f][n] = v
        out[q] = dict(X=X, y=np.array([r[2] for r in rs]), **{f: np.array(v) for f, v in A.items()})
    return out


if __name__ == '__main__':
    R = make(tiles.cached())
    C = collections.Counter
    for q, r in R.items():
        np.savez(os.path.join(os.environ['OSDS_SENSE_WORK'], q + '.npz'), **r)
        print(q, len(r['y']), 'classes', dict(C(r['y'].tolist())), 'in town', int(r['town'].sum()))
        for g in ('region', 'metro'):
            print('  ', {str(m): [int(((r[g] == m) & (r['y'] == c)).sum()) for c in range(r['y'].max() + 1)] for m in sorted(set(r[g].tolist()))})
        print('   rule', [[int(((r['y'] == a) & (r['rule'] == b)).sum()) for b in range(3)] for a in range(r['y'].max() + 1)], 'chance', np.percentile(r['chance'], [0, 25, 50, 75, 100]).round(2))
