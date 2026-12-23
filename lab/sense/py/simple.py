"""Could something simpler than the net do it? Two rivals on the same folds of unseen metro groups, fitted on the training part only:
one size limit for outbuildings in today's rule, and a table of odds by size (12 steps) and the rule's answer."""
import os
import numpy as np
import train

if __name__ == '__main__':
    t = train.Task('use')
    area = np.load(os.path.join(train.WORK, 'use.npz'))['area']
    for name, split in (('unseen metro groups', train.folds(t.metro, 5)), ('unseen region', t.region)):
        size_hit, table_hit, table, cuts = np.zeros(len(t.y)), np.zeros(len(t.y)), np.zeros((len(t.y), 3)), []
        for f in np.unique(split):
            tr, te = np.where(split != f)[0], np.where(split == f)[0]
            pick = lambda s, i: np.where(area[i] < s, 1, np.where(t.flag[i] == 1, 0, 2))
            s = max(range(30, 151, 5), key=lambda s: train.balanced((pick(s, tr) == t.y[tr]).astype(float), t.y[tr]))
            cuts.append(s)
            size_hit[te] = pick(s, te) == t.y[te]
            edge = np.quantile(area[tr], np.linspace(0, 1, 13)[1:-1])
            state = np.searchsorted(edge, area) * 2 + t.flag
            table[te] = train.odds_of(state[tr], t.y[tr], 24, 3)[state[te]]
        table_hit = (table.argmax(1) == t.y).astype(float)
        for where, m in (('all rows', np.ones(len(t.y), bool)), ('not in town', ~t.town)):
            print('%s, %s: size limit %s m2 balanced %.3f | size table log loss %.3f balanced %.3f' % (name, where, cuts, train.balanced(size_hit[m], t.y[m]), train.loss(table[m], t.y[m]).mean(), train.balanced(table_hit[m], t.y[m])))
