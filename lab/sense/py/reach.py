"""Mark 8: on the 40 audit tiles, how many buildings the use net is asked about and how many answers it changes.

Asked: no use from the map, none from the building inventory (one structure point alone in the outline), not in town.
Also a check the net never trained on: the inventory's own word on untagged buildings. It is modelled, not truth.
"""
import collections, json, os
import numpy as np
import features, mvt, rows, tiles
from export_tiles import PICK


def inventory(t):
    """{building row: use} for outlines with exactly one inventory point in them."""
    try:
        P = json.loads(mvt.slurp('nsi-uses-v2-%d-%d' % (t['x'], t['y'])))
    except (OSError, ValueError):
        return None
    hit = collections.defaultdict(list)
    for p in P:
        q = (p[0] * t['side'], p[1] * t['side'])
        for i, b in enumerate(t['b']):
            lo, hi = b['ring'].min(0), b['ring'].max(0)
            if lo[0] <= q[0] <= hi[0] and lo[1] <= q[1] <= hi[1] and tiles.inside(b['ring'], q):
                hit[i].append(p[2])
    return {i: v[0] for i, v in hit.items() if len(v) == 1 and v[0]}


def answers(net, t, ids):
    """The net's pick for the rows, today's rule where it is not sure."""
    if not ids:
        return np.zeros(0, int), np.zeros(0, int)
    B = t['b']
    F = features.of_tile([b['ring'] for b in B], [b['minh'] for b in B], t['side'], ids)
    prior = np.array([net['weights']['prior_yes'] if rows.says_home(B[i]) else net['weights']['prior_no'] for i in ids])
    w = {k: np.array(v) for k, v in net['weights'].items()}
    q = features.mix(features.forward(w, F), prior, w['train_share'], net['strength'])
    rule = np.array([rows.rule_use(B[i]) for i in ids])
    return np.where(q.max(1) >= net['min_sure'], q.argmax(1), rule), rule


def reach(net, T, tile_keys):
    all_n, out = 0, {'with the inventory': np.zeros((3, 3), int), 'inventory not at hand': np.zeros((3, 3), int)}
    for k in tile_keys:
        t = T[k]
        inv, town = inventory(t) or {}, rows.in_town(t)
        all_n += len(t['b'])
        ids = [i for i, b in enumerate(t['b']) if b['cls'] is None and b['minh'] <= .5 and not town[i]]
        a, r = answers(net, t, ids)
        for i, x, y in zip(ids, a, r):
            out['inventory not at hand'][y, x] += 1
            if i not in inv:
                out['with the inventory'][y, x] += 1
    return all_n, out


def outside_check(net, T):
    """Untagged buildings the inventory names: [says single family or duplex, says something else] x rule, net."""
    M = {}
    for k, t in T.items():
        inv = inventory(t)
        if not inv:
            continue
        town = rows.in_town(t)
        ids = [i for i in inv if t['b'][i]['cls'] is None and t['b'][i]['minh'] <= .5 and not town[i]]
        a, r = answers(net, t, ids)
        for i, x, y in zip(ids, a, r):
            m = M.setdefault('home' if inv[i] in ('single_family', 'duplex') else inv[i], {'rule': [0, 0, 0], 'net': [0, 0, 0]})
            m['rule'][y] += 1
            m['net'][x] += 1
    return M


if __name__ == '__main__':
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'data', 'knowledge', 'sense', 'net', 'use.json')
    with open(os.environ.get('OSDS_SENSE_NET', root), encoding='utf-8') as f:
        net = json.load(f)
    T = tiles.cached()
    n, out = reach(net, T, [v[:2] for v in PICK.values()])
    res = {'buildings': n}
    for k, m in out.items():
        changed = int(m.sum() - np.trace(m))
        res[k] = {'asked': int(m.sum()), 'changed': changed, 'changed_share': round(changed / n, 4), 'rule_to_net': m.tolist()}
        print(k, res[k])
    res['outside_check'] = outside_check(net, T)
    print(n, 'buildings on 40 tiles;', 'inventory check', json.dumps(res['outside_check']))
    with open(os.path.join(os.environ['OSDS_SENSE_WORK'], 'reach.json'), 'w', encoding='utf-8') as f:
        json.dump(res, f)
