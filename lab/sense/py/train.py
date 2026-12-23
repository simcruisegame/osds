"""Trains and judges the nets by the gate in lab/sense/README.md. numpy only.

  python lab/sense/py/train.py          scores of both nets on places kept out of training -> OSDS_SENSE_WORK/scores.json

Every choice (size, weight decay, way of training, temperature, strength, min_sure) is made on inner folds of the
training part. The rule's odds are fitted on the training part too.
"""
import os
for v in ('OMP_NUM_THREADS', 'OPENBLAS_NUM_THREADS', 'MKL_NUM_THREADS'):
    os.environ[v] = '1'
import itertools, json, sys
from concurrent.futures import ProcessPoolExecutor
import numpy as np
from features import forward, mix

WORK = os.environ.get('OSDS_SENSE_WORK', '.')
WORKERS = int(os.environ.get('OSDS_SENSE_WORKERS', 3))
SEEDS = 5
GRID = list(itertools.product((16, 32), (1e-4, 3e-3), ('plain', 'through')))
TEMPS, STRENGTHS, SURES = (1.0, 1.5, 2.0), (0.5, 0.75, 1.0), (0.0, 0.5, 0.6, 0.7)


def share(y, k):
    return (np.bincount(y, minlength=k) + 1) / (len(y) + k)


def fit(X, y, prior, k, hid, decay, how, seed, epochs=40):
    """Adam on the log loss. 'through' trains the odds after the mix with the prior, so the net learns only what the rule does not know."""
    rng = np.random.default_rng(1000 + seed)
    mean, std = X.mean(0), X.std(0) + 1e-6
    x = np.clip((X - mean) / std, -5, 5)
    s = share(y, k)
    off = np.log(np.maximum(prior, 1e-4)) - np.log(s) if how == 'through' else np.zeros((len(y), k))
    P = [rng.normal(0, np.sqrt(2 / 13), (hid, 13)), np.zeros(hid), rng.normal(0, .1, (k, hid)), np.zeros(k)]
    m, v, T, t = [0 * p for p in P], [0 * p for p in P], np.eye(k)[y], 0
    steps = epochs * max(1, len(y) // 256)
    for _ in range(epochs):
        for ix in np.array_split(rng.permutation(len(y)), max(1, len(y) // 256)):
            xb = x[ix]
            z = xb @ P[0].T + P[1]
            h = np.maximum(0, z)
            l = h @ P[2].T + P[3] + off[ix]
            q = np.exp(l - l.max(1, keepdims=True))
            q /= q.sum(1, keepdims=True)
            g = (q - T[ix]) / len(ix)
            gh = (g @ P[2]) * (z > 0)
            t += 1
            lr = 3e-3 * .5 * (1 + np.cos(np.pi * t / steps))
            for i, d in enumerate((gh.T @ xb + decay * P[0], gh.sum(0), g.T @ h + decay * P[2], g.sum(0))):
                m[i] = .9 * m[i] + .1 * d
                v[i] = .999 * v[i] + .001 * d * d
                P[i] = P[i] - lr * (m[i] / (1 - .9 ** t)) / (np.sqrt(v[i] / (1 - .999 ** t)) + 1e-8)
    return dict(mean=mean, std=std, w1=P[0].ravel(), b1=P[1], w2=P[2].ravel(), b2=P[3], train_share=s)


def cooled(net, temp):
    return dict(net, w2=net['w2'] / temp, b2=net['b2'] / temp)


def odds_of(state, y, n, k):
    """P(class given the rule's state), n x k, a little smoothed."""
    return np.array([(np.bincount(y[state == s], minlength=k) + 1) / ((state == s).sum() + k) for s in range(n)])


def loss(q, y):
    return -np.log(np.maximum(q[np.arange(len(y)), y], 1e-4))


def balanced(hit, y):
    return float(np.mean([hit[y == c].mean() for c in np.unique(y)]))


def folds(groups, n):
    """Whole groups, biggest first, each to the fold with the fewest rows."""
    names, size = np.unique(groups, return_counts=True)
    room, where = [0] * n, {}
    for i in np.argsort(-size, kind='stable'):
        f = int(np.argmin(room))
        where[names[i]] = f
        room[f] += size[i]
    return np.array([where[g] for g in groups])


class Task:
    def __init__(self, name):
        d = dict(np.load(os.path.join(WORK, name + '.npz')))
        self.name, self.X, self.y, self.metro, self.region = name, d['X'], d['y'], d['metro'], d['region']
        self.k = 3 if name == 'use' else 2
        self.rule, self.flag, self.chance, self.town = d['rule'], d['flag'].astype(int), d['chance'], d['town']

    def prior(self, tr, te):
        """What the game mixes with: its own yes/no answer for use, its own chance for roof."""
        if self.name == 'roof':
            c = self.chance[te]
            return np.stack([1 - c, c], 1)
        return odds_of(self.flag[tr], self.y[tr], 2, 3)[self.flag[te]]

    def rival(self, tr, te):
        """The strongest reading of today's rule, which the net is judged against."""
        if self.name == 'roof':
            s = lambda i: (self.chance[i] > .85).astype(int)
            fitted = odds_of(s(tr), self.y[tr], 2, 2)[s(te)]
            plain = self.prior(tr, te)
            own = odds_of(s(tr), self.y[tr], 2, 2)[s(tr)]
            return fitted if loss(own, self.y[tr]).mean() < loss(self.prior(tr, tr), self.y[tr]).mean() else plain
        return odds_of(self.rule[tr], self.y[tr], 3, 3)[self.rule[te]]

    def hits(self, q, te, sure):
        """How often the answer is right: use picks one, roof draws with the chance."""
        if self.name == 'roof':
            return q[np.arange(len(te)), self.y[te]]
        pick = np.where(q.max(1) >= sure, q.argmax(1), self.rule[te])
        return (pick == self.y[te]).astype(float)


def choose(task, tr, pool_map):
    f = folds(task.metro[tr], 4)
    jobs = [(task.name, tr[f != i], tr[f == i], g, 0) for g in GRID for i in range(4)]
    raws = list(pool_map(run, jobs))
    best = None
    for gi, g in enumerate(GRID):
        part = raws[gi * 4:gi * 4 + 4]
        for temp in TEMPS:
            for s in STRENGTHS:
                L, q_all, te_all = [], [], []
                for (a, b, net), i in zip(part, range(4)):
                    q = mix(forward(cooled(net, temp), task.X[b]), task.prior(a, b), net['train_share'], s)
                    L.append(loss(q, task.y[b]))
                    q_all.append(q)
                    te_all.append(b)
                v = np.concatenate(L).mean()
                if best is None or v < best[0]:
                    best = (v, g, temp, s, np.concatenate(q_all), np.concatenate(te_all))
    v, g, temp, s, q, te = best
    sure = max(SURES, key=lambda c: (balanced(task.hits(q, te, c), task.y[te]), c)) if task.name == 'use' else 0.0
    return dict(hid=g[0], decay=g[1], how=g[2], temp=temp, strength=s, min_sure=sure)


TASKS = {}


def run(job):
    name, a, b, (hid, decay, how), seed = job
    if name not in TASKS:
        TASKS[name] = Task(name)
    t = TASKS[name]
    return a, b, fit(t.X[a], t.y[a], t.prior(a, a), t.k, hid, decay, how, seed)


def common(task, tr, te):
    """The most common answer of the region, from the training part (of all of it where the region is not in it)."""
    out = np.zeros((len(te), task.k))
    for r in np.unique(task.region[te]):
        s = tr[task.region[tr] == r]
        out[task.region[te] == r] = share(task.y[s if len(s) else tr], task.k)
    return out


def ece(q, right):
    c = q.max(1)
    return float(sum(len(b) / len(c) * abs(c[b].mean() - right[b].mean()) for b in np.array_split(np.argsort(c, kind='stable'), 10)))


def judge(task, split, pool_map):
    """Out-of-fold answers of each seed, the rule and the plain baseline."""
    n, k = len(task.y), task.k
    Q, H = np.zeros((SEEDS, n, k)), np.zeros((SEEDS, n))
    rule, base, picks = np.zeros((n, k)), np.zeros((n, k)), []
    for f in np.unique(split):
        tr, te = np.where(split != f)[0], np.where(split == f)[0]
        c = choose(task, tr, pool_map)
        picks.append(dict(c, fold=str(f), rows=len(te)))
        for s, (_, _, net) in enumerate(pool_map(run, [(task.name, tr, te, (c['hid'], c['decay'], c['how']), s) for s in range(SEEDS)])):
            q = mix(forward(cooled(net, c['temp']), task.X[te]), task.prior(tr, te), net['train_share'], c['strength'])
            Q[s, te], H[s, te] = q, task.hits(q, te, c['min_sure'])
        rule[te], base[te] = task.rival(tr, te), common(task, tr, te)
    y = task.y
    rule_hit = (task.rule == y).astype(float) if task.name == 'use' else np.where(y == 1, task.chance, 1 - task.chance)
    base_hit = (base.argmax(1) == y).astype(float)

    def score(m):
        """Net (mean and worst seed), rule and baseline on the rows m."""
        ll = [float(loss(Q[s, m], y[m]).mean()) for s in range(SEEDS)]
        ba = [balanced(H[s, m], y[m]) for s in range(SEEDS)]
        return dict(rows=int(m.sum()), classes=np.bincount(y[m], minlength=k).tolist(), net_loss=float(np.mean(ll)), net_loss_worst=max(ll), rule_loss=float(loss(rule[m], y[m]).mean()),
                    common_loss=float(loss(base[m], y[m]).mean()), net_bal=float(np.mean(ba)), net_bal_worst=min(ba), rule_bal=balanced(rule_hit[m], y[m]), common_bal=balanced(base_hit[m], y[m]))
    out = dict(all=score(np.ones(n, bool)), region={str(r): score(task.region == r) for r in np.unique(task.region)}, metro={str(g): score(task.metro == g) for g in np.unique(task.metro) if (task.metro == g).sum() >= 30}, fold={str(f): score(split == f) for f in np.unique(split)}, chosen=picks)
    out['not_in_town'] = score(~task.town)
    out['ece'] = [ece(Q[s], (Q[s].argmax(1) == y).astype(float)) for s in range(SEEDS)]
    return out


def marks(task, a, b):
    """The pass marks of the README, on the mean of the seeds and on the worst one."""
    A, metros = a['all'], a['metro'].values()
    lower = np.mean([m['net_loss'] < m['rule_loss'] for m in metros])
    region = {r: s['net_bal'] - s['rule_bal'] for r, s in a['region'].items() if s['rows'] >= 200}
    return {
        '1 log loss 10 % under the prior': [A['net_loss'] <= .9 * A['rule_loss'] and A['net_loss_worst'] <= .9 * A['rule_loss'], '%.3f (worst seed %.3f) against %.3f' % (A['net_loss'], A['net_loss_worst'], A['rule_loss'])],
        '2 balanced accuracy 3 points over the rule': [A['net_bal_worst'] >= A['rule_bal'] + .03, '%.3f (worst seed %.3f) against %.3f' % (A['net_bal'], A['net_bal_worst'], A['rule_bal'])],
        '3 lower loss in 70 % of metro groups': [bool(lower >= .7), '%.0f %% of %d' % (lower * 100, len(metros))],
        '4 no region loses over 2 points': [min(region.values(), default=-1) >= -.02, ', '.join('%s %+.1f' % (r, d * 100) for r, d in region.items())],
        '5 calibration error': [max(a['ece']) <= .05, 'mean %.3f, worst %.3f' % (np.mean(a['ece']), max(a['ece']))],
        '6 lower loss with a region left out': [b['all']['net_loss'] < b['all']['rule_loss'], '%.3f against %.3f' % (b['all']['net_loss'], b['all']['rule_loss'])],
        '7 enough rows': [A['rows'] >= 200 and len(np.unique(task.metro)) >= 5 and min(A['classes']) >= 100, '%d rows, %d metro groups, rarest class %d' % (A['rows'], len(np.unique(task.metro)), min(A['classes']))]}


def main():
    out = {}
    with ProcessPoolExecutor(WORKERS) as pool:
        for name in sys.argv[1:] or ('use', 'roof'):
            t = Task(name)
            a = judge(t, folds(t.metro, 5), pool.map)
            b = judge(t, t.region, pool.map)
            m = marks(t, a, b)
            out[name] = dict(metro_groups=a, regions_left_out=b, marks={k: dict(passed=bool(v[0]), result=v[1]) for k, v in m.items()})
            print('==', name)
            for which, s in (('metro groups', a), ('region left out', b)):
                for part in ('all', 'not_in_town'):
                    print(' ', which, part, {k: round(v, 3) if isinstance(v, float) else v for k, v in s[part].items()})
                for r, v in s['region'].items():
                    print('     ', r, {k: round(x, 3) if isinstance(x, float) else x for k, x in v.items()})
                print('    chosen', s['chosen'])
            for k, v in m.items():
                print('  ', 'PASS' if v[0] else 'FAIL', k, v[1])
    with open(os.path.join(WORK, 'scores.json'), 'w', encoding='utf-8') as f:
        json.dump(out, f, indent=1)


if __name__ == '__main__':
    main()
