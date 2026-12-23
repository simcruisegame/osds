"""Trains the final nets on every row and writes data/knowledge/sense/net/*.json. Run rows.py and train.py first, then

  python lab/sense/py/export.py            a candidate, always with weights, to OSDS_SENSE_WORK/candidate-use.json
  python lab/sense/py/export.py --ship     after reach.py: a net that passed every mark with weights, else enabled false and none
"""
import json, os, sys
from concurrent.futures import ProcessPoolExecutor
import numpy as np
import train
from pack import INPUTS, NETS

WORK = os.environ['OSDS_SENSE_WORK']
NET = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'data', 'knowledge', 'sense', 'net')
CREDIT = '© OpenStreetMap contributors (ODbL 1.0), through Overture Maps'


def six(v):
    return [float('%.6g' % x) for x in np.ravel(v)]


def dump(path, d):
    """Readable: one line for each short value, scores one line for each part."""
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('{\n' + ',\n'.join(' %s: %s' % (json.dumps(k), json.dumps(v, ensure_ascii=False) if k not in ('weights', 'scores', 'marks')
                else '{\n' + ',\n'.join('  %s: %s' % (json.dumps(a), json.dumps(b, ensure_ascii=False)) for a, b in v.items()) + '\n }') for k, v in d.items()) + '\n}\n')


def tidy(s):
    return {k: (round(v, 4) if isinstance(v, float) else v) for k, v in s.items()}


def main(ship):
    with open(os.path.join(WORK, 'scores.json'), encoding='utf-8') as f:
        scores = json.load(f)
    os.makedirs(NET, exist_ok=True)
    for name, cl in NETS.items():
        S = scores[name]
        marks = {k: [v['passed'], v['result']] for k, v in S['marks'].items()}
        if ship and name == 'use':
            with open(os.path.join(WORK, 'reach.json'), encoding='utf-8') as f:
                r = json.load(f)['with the inventory']
            marks['8 changes at least 1 % of buildings'] = [r['changed_share'] >= .01, 'asked about %d, changed %d of all buildings on 40 tiles (%.1f %%)' % (r['asked'], r['changed'], 100 * r['changed_share'])]
        ok = all(v[0] for v in marks.values())
        a, b = S['metro_groups'], S['regions_left_out']
        t = train.Task(name)
        d = {'version': 1, 'about': 'A very small net that shifts the odds of today\'s rule (docs/adr/0013-world-sense.md). How it was judged: lab/sense/README.md.', 'credit': CREDIT, 'licence': 'listed under ODbL 1.0 to be safe', 'data': 'Overture Maps release 2026-12-16 as saved by the game; labels are OpenStreetMap building tags', 'inputs': INPUTS, 'classes': cl,
             'rows': len(t.y), 'rows_by_class': np.bincount(t.y).tolist(), 'metro_groups': len(np.unique(t.metro)), 'enabled': bool(ok)}
        weights = None
        if (ok or not ship) and name == 'use':
            everything = np.arange(len(t.y))
            with ProcessPoolExecutor(train.WORKERS) as pool:
                c = train.choose(t, everything, pool.map)
            net = train.cooled(train.fit(t.X, t.y, t.prior(everything, everything), t.k, c['hid'], c['decay'], c['how'], 0), c['temp'])
            yes_no = train.odds_of(t.flag, t.y, 2, 3)
            d.update(n_hid=c['hid'], strength=c['strength'], min_sure=c['min_sure'], chosen_on_inner_folds=c)
            weights = {k: six(net[k]) for k in ('mean', 'std', 'train_share', 'w1', 'b1', 'w2', 'b2')}
            weights.update(prior_yes=six(yes_no[1]), prior_no=six(yes_no[0]))
            d['prior'] = 'odds of the classes when today\'s rule makes the building a house (a recipe:house of 0.5 or more: height to 12.5 m, up to 450 m2, no shop or school in it; under 60 m2 counts too) and when it does not'
        else:
            d.update(n_hid=16, strength=0.5, min_sure=0.0)
        d['marks'] = marks
        d['scores'] = {'unseen metro groups, all rows': tidy(a['all']), 'unseen metro groups, not in town': tidy(a['not_in_town']), 'calibration error by seed': [round(x, 4) for x in a['ece']], 'unseen region, all rows': tidy(b['all'])}
        d['scores'].update({'unseen metro groups, fold ' + k: tidy(v) for k, v in a['fold'].items()})
        d['scores'].update({'unseen metro groups, ' + k: tidy(v) for k, v in a['region'].items()})
        d['scores'].update({'unseen region ' + k: tidy(v) for k, v in b['region'].items()})
        if weights:
            d['weights'] = weights
        if ship:
            dump(os.path.join(NET, name + '.json'), d)
            print(name, 'enabled' if ok else 'left out', marks)
        elif weights:
            dump(os.path.join(WORK, 'candidate-use.json'), d)
            print('candidate', c)


if __name__ == '__main__':
    main('--ship' in sys.argv)
