"""The net `use` as the game asks it: with the guard on small homes (OsdsSenseCore UseHere). Needs use.npz of rows.py.

  python lab/sense/py/guard.py            one seed, the shipped settings, whole metro groups held out
  python lab/sense/py/guard.py --cap 150  the same, trained and judged on at most 150 rows of a class from one metro group

Prints home recall by size, the balanced accuracy of every metro group, and what a higher min_sure would cost.
A lost home counts twice a missed shed (a choice, not a measurement).
"""
import json, os, sys
import numpy as np
import train
from features import forward, mix

HERE = os.path.dirname(os.path.abspath(__file__))
SENSE = os.path.join(HERE, '..', '..', '..', 'data', 'knowledge', 'sense')


def guarded(q, X, area, rule, sure, law):
    """The game's answer: the net's, but an outbuilding only when very small, or small, very likely and behind a larger building."""
    pick = np.where(q.max(1) >= sure, q.argmax(1), rule)
    larger = 30 * X[:, NEAR] <= law['outbuilding_home_m']  # the input is in 30 m
    fits = (area < law['outbuilding_sure_m2']) | ((area < law['outbuilding_max_m2']) & (q[:, 1] >= law['outbuilding_odds']) & larger)
    return np.where((pick == 1) & ~fits, rule, pick)


def main():
    from pack import INPUTS
    global NEAR
    NEAR = INPUTS.index('d_bigger')
    with open(os.path.join(SENSE, 'laws.json'), encoding='utf-8') as f:
        law = {r['id']: r['value'] for r in json.load(f)['laws']}
    with open(os.path.join(SENSE, 'net', 'use.json'), encoding='utf-8') as f:
        c = json.load(f)['chosen_on_inner_folds']
    t = train.Task('use')
    area = np.load(os.path.join(train.WORK, 'use.npz'))['area']
    keep = np.arange(len(t.y))
    if '--cap' in sys.argv:
        cap, rng = int(sys.argv[sys.argv.index('--cap') + 1]), np.random.default_rng(45)
        keep = np.sort(np.concatenate([rng.permutation(np.where((t.metro == g) & (t.y == k))[0])[:cap] for g in np.unique(t.metro) for k in range(3)]))
    for f in ('X', 'y', 'metro', 'region', 'rule', 'flag', 'chance', 'town'):
        setattr(t, f, getattr(t, f)[keep])
    area, split = area[keep], train.folds(t.metro, 5)
    Q, R = np.zeros((len(t.y), 3)), np.zeros((len(t.y), 3))
    for f in np.unique(split):
        tr, te = np.where(split != f)[0], np.where(split == f)[0]
        net = train.cooled(train.fit(t.X[tr], t.y[tr], t.prior(tr, tr), 3, c['hid'], c['decay'], c['how'], 0), c['temp'])
        Q[te], R[te] = mix(forward(net, t.X[te]), t.prior(tr, te), net['train_share'], c['strength']), t.rival(tr, te)
    ways = {'rule': t.rule, 'net': Q.argmax(1), 'net, guarded': guarded(Q, t.X, area, t.rule, 0.0, law)}
    print('%d rows %s; log loss net %.3f, rule %.3f' % (len(t.y), np.bincount(t.y).tolist(), train.loss(Q, t.y).mean(), train.loss(R, t.y).mean()))
    for n, p in ways.items():
        ok = p == t.y
        print('%-13s balanced %.1f %%, recall home %.1f, outbuilding %.1f, other %.1f; homes made outbuildings %d' % (n, 100 * train.balanced(ok.astype(float), t.y), *[100 * ok[t.y == k].mean() for k in range(3)], ((t.y == 0) & (p == 1)).sum()))
    print('home recall by size, m2:')
    for a, b in ((0, 45), (45, 75), (75, 90), (90, 150), (150, 1e9)):
        m = (t.y == 0) & (area >= a) & (area < b)
        print('  %3d-%-4s %5d homes ' % (a, '' if b > 1e6 else int(b), m.sum()), ', '.join('%s %.1f' % (n, 100 * (p[m] == 0).mean()) for n, p in ways.items()))
    for f in np.unique(split):
        m = split == f
        print('fold %d' % f, ', '.join('%s %.1f' % (n, 100 * train.balanced((p[m] == t.y[m]).astype(float), t.y[m])) for n, p in ways.items()))
    worse = {n: 0 for n in ways}
    for g in np.unique(t.metro):
        m = t.metro == g
        if m.sum() < 30:
            continue
        s = {n: 100 * train.balanced((p[m] == t.y[m]).astype(float), t.y[m]) for n, p in ways.items()}
        for n in ways:
            worse[n] += s[n] < s['rule'] - 1e-9
        print('  %-34s %5d rows ' % (g, m.sum()), ', '.join('%s %.1f' % (n, v) for n, v in s.items()))
    print('metro groups below the rule:', worse)
    for sure in (0.0, 0.4, 0.5, 0.6, 0.7, 0.8):
        p = guarded(Q, t.X, area, t.rule, sure, law)
        print('min_sure %.1f: cost %d (lost homes x2 %d, other faults %d), balanced %.1f' % (sure, 2 * ((t.y == 0) & (p != 0)).sum() + ((t.y != 0) & (p != t.y)).sum(), ((t.y == 0) & (p != 0)).sum(), ((t.y != 0) & (p != t.y)).sum(), 100 * train.balanced((p == t.y).astype(float), t.y)))


if __name__ == '__main__':
    main()
