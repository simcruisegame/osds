"""Checks data/knowledge/sense/*.json and writes sense.pack.txt, the one file the game reads.

  python lab/sense/py/pack.py           check, then write the pack
  python lab/sense/py/pack.py --check   check only; exit 1 when the pack is not what the JSON makes

The pack format is the shared contract, version 1 (docs/adr/0013-world-sense.md, lab/sense/README.md).
"""
import json, math, os, re, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..'))
KNOW = os.path.join(ROOT, 'data', 'knowledge')
SENSE = os.path.join(KNOW, 'sense')
VERSION = 1
GROUND = ('ground.lawn', 'ground.soil', 'ground.paved', 'ground.walk', 'roof', 'wall')
ZONES = ('front', 'porch', 'side', 'back', 'drive', 'kerb', 'back_lot', 'roof', 'roadside')
FLAGS = ('solid', 'see_through', 'flat_only')
RELATIONS = {'against_back_wall': ('back',), 'against_side_wall': ('side',), 'back_corner': ('back',), 'back_middle': ('back',), 'near_member': ('back', 'side')}
CODE_DRAWS = ('shed', 'condenser')
WORD_PREFIX = ('kind:', 'osm:', 'use:', 'wall:')
LAWS = ('front_street_max_m home_min_m2 home_max_m2 side_max_m back_max_m back_min_m row_gap_m road_clear_m water_clear_m '
        'line_return_behind_m panel_m gate_w_m panel_step_max_m corner_gap_max_m flat_slope_max drive_margin_m door_clear_m '
        'mapped_line_m shared_line_m shared_line_deg siding_max_h_m block_cell_m block_habit scene_cell_m things_per_home '
        'things_per_tile fence_tris_per_tile asks_per_tile narrow_gap_m run_max_m run_sag_m rural_homes pool_max_m2 shed_apart_m '
        'small_building_m2 mapped_gap_m outbuilding_sure_m2 outbuilding_max_m2 outbuilding_home_m outbuilding_odds').split()
ASKS = ('home.back_fence home.fence_front home.fence_kind home.condenser home.shed home.grill home.swing home.picnic_table home.doghouse home.compost').split()
FENCE = {'board': 'line.fence.board', 'vinyl': 'line.fence.vinyl', 'block_wall': 'line.wall.block', 'chain_link': 'line.fence.chain_link',
         'picket': 'line.fence.picket', 'rail': 'line.fence.rail', 'wire': 'line.fence.wire'}
BY_AREA = ('home.back_fence', 'home.fence_front', 'home.fence_kind', 'home.condenser')  # every state has its own number
GRID = os.path.join(ROOT, 'Source', 'OSDS', 'Private', 'World', 'OsdsWallMixData.inl')
INPUTS = 'ln_area ln_long ln_short aspect fill near50 near120 ln_med ln_rel ln_big d1 d_bigger on_tile'.split()
NETS = {'use': ['home', 'outbuilding', 'other'], 'roof': ['flat', 'pitched']}
SEASONS = ('winter', 'spring', 'summer', 'autumn', 'wet', 'dry')
# Only here so that the check can refuse them: makers whose names tend to slip into yard, car and shop words.
BRANDS = ('weber traeger carrier trane lennox goodyear michelin coleman rubbermaid keter suncast tesla ford toyota honda chevrolet jeep '
          'coca pepsi starbucks mcdonalds walmart costco amazon ikea lego').split()


class Bad(Exception):
    pass


def number(v):
    """Shortest plain decimal; no exponent for the sizes used here."""
    if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v):
        raise Bad('not a number: %r' % (v,))
    return repr(int(v)) if float(v).is_integer() and abs(v) < 1e15 else repr(float(v))


def weight(v):
    return '0' if v == 0 else '%.6g' % v


def read(path):
    with open(path, encoding='utf-8') as f:
        def pairs(p):
            d = dict(p)
            if len(d) != len(p):
                raise Bad('%s: a key stands twice in one object: %s' % (path, sorted(k for k, _ in p)))
            return d
        return json.load(f, object_pairs_hook=pairs)


def load(folder=SENSE):
    book = {n: read(os.path.join(folder, n + '.json')) for n in ('classes', 'laws', 'shares', 'relations', 'scenes')}
    book['nets'] = {}
    for n in NETS:
        p = os.path.join(folder, 'net', n + '.json')
        if os.path.exists(p):
            book['nets'][n] = read(p)
    return book


def place_facts():
    """Facts the place graph and the climate table can state."""
    text = ''
    for path in (os.path.join(KNOW, 'place-graph.json'), os.path.join(ROOT, 'Source', 'OSDS', 'Private', 'Knowledge', 'OsdsClimate.cpp')):
        with open(path, encoding='utf-8') as f:
            text += f.read()
    return set(re.findall(r'(?:region|climate|season):[a-z_]+', text)) | {'season:' + s for s in SEASONS} | {'lot:wide', 'lot:row', 'lot:rural', 'lot:pool'}


def grid():
    """The game's map of states (OsdsWallMix::AreaAt): (south, west, step, rows of codes from south to north)."""
    with open(GRID, encoding='utf-8') as f:
        t = f.read()
    lat, lon, step = (float(re.search(k + r' = ([-0-9.]+)', t).group(1)) for k in ('GridLat0', 'GridLon0', 'GridStep'))
    cells = []
    for row in re.findall(r'"([^"]*)"', t[t.index('GridRows[]'):].split('};')[0]):
        cells.append([a for a, n in re.findall(r'([A-Z][A-Z0-9]|--|\.\.)(\d+)', row) for _ in range(int(n))])
    return lat, lon, step, cells


def area_fact(lat, lon):
    """What OsdsWallMix::AreaAt and AreaFact (OsdsSenseCore.h) say of a place: 'area:TX'."""
    if lon < -154 and lat < 23:
        code = 'HI'
    elif lat > 51:
        code = 'AK'
    else:
        lat0, lon0, step, rows = grid()
        row = rows[min(max(math.floor((lat - lat0) / step), 0), len(rows) - 1)]
        at = max(math.floor((lon - lon0) / step), 0)
        code = row[at] if at < len(row) else 'OH'
    if code == 'CA':
        def line(p):
            if lat <= p[0][0]:
                return p[0][1]
            for (a, x), (b, y) in zip(p, p[1:]):
                if lat <= b:
                    return x + (y - x) * (lat - a) / (b - a)
            return p[-1][1]
        if lat < 34.2:
            coast = lon < line([(32.5, -117.0), (33.2, -117.2), (34.0, -118.35)])
        else:
            coast = lon < line([(34.2, -118.8), (35.0, -119.9), (36.0, -120.8), (37.0, -121.3), (37.6, -121.5), (38.3, -122.1), (39.0, -122.8), (42.0, -123.5)])
        code = ('C1' if coast else 'C2') + ('S' if lat < 35.8 else 'N')
    elif code == 'TX' and lon < -103:
        code = 'TXW'
    return 'area:' + code


def area_codes():
    """Every area the game can name (AreaFact in OsdsSenseCore.h)."""
    codes = {a for row in grid()[3] for a in row if a.isalpha()} | {'AK', 'HI'}
    return (codes - {'CA'}) | {'C1N', 'C1S', 'C2N', 'C2S', 'TXW'}


def sourced(row, sources, what):
    s = row.get('source')
    if not s:
        raise Bad('%s has no source' % what)
    if s != 'estimate' and s not in sources:
        raise Bad('%s: source %r is not in the sources block' % (what, s))


def once(seen, key, what):
    if key in seen:
        raise Bad('%s stands twice: %s' % (what, key))
    seen.add(key)


def in_range(pair, what):
    if len(pair) != 2 or not 0 <= pair[0] <= pair[1]:
        raise Bad('%s: range out of order: %r' % (what, pair))


def classes(data):
    """Rows in tree order with everything inherited filled in."""
    src, by, kids = data.get('sources', {}), {}, {}
    for r in data['classes']:
        i = r['id']
        if not re.fullmatch(r'[a-z0-9_]+(\.[a-z0-9_]+)*', i):
            raise Bad('class id %r' % i)
        if i in by:
            raise Bad('class stands twice: %s' % i)
        sourced(r, src, 'class ' + i)
        by[i] = r
    for i, r in by.items():
        p = r.get('parent', '-')
        if p != '-' and p not in by:
            raise Bad('class %s: missing parent %s' % (i, p))
        kids.setdefault(p, []).append(i)
    for i in by:
        seen, p = set(), i
        while p != '-':
            if p in seen:
                raise Bad('class %s: its parents make a loop' % i)
            seen.add(p)
            p = by[p].get('parent', '-')
    for i, r in by.items():
        if r.get('parent', '-') != (i.rsplit('.', 1)[0] if '.' in i else '-'):
            raise Bad('class %s: the id must be the parent and one more word' % i)
    out = []

    def walk(i, up):
        r, d = by[i], dict(up)
        for k, allowed in (('stands_on', GROUND), ('zones', ZONES), ('flags', FLAGS)):
            if k in r:
                for v in r[k]:
                    if v not in allowed:
                        raise Bad('class %s: unknown %s %r' % (i, k, v))
                d[k] = r[k]
        if 'height_m' in r:
            in_range(r['height_m'], 'class ' + i)
            d['height_m'] = r['height_m']
        if 'radius_m' in r:
            if r['radius_m'] < 0:
                raise Bad('class %s: radius under 0' % i)
            d['radius_m'] = r['radius_m']
        d['id'], d['parent'] = i, r.get('parent', '-')
        out.append(d)
        for k in kids.get(i, []):
            walk(k, d)
    for root in kids.get('-', []):
        walk(root, {'stands_on': [], 'zones': [], 'flags': [], 'height_m': [0, 0], 'radius_m': 0})
    return out


def words(data, known):
    seen, out = set(), []
    for r in data['words']:
        once(seen, r['word'], 'word')
        sourced(r, data.get('sources', {}), 'word ' + r['word'])
        if not r['word'].startswith(WORD_PREFIX) or r['word'] != r['word'].lower() or re.search(r'\s', r['word']):
            raise Bad('word %r' % r['word'])
        if r['class'] not in known:
            raise Bad('word %s: no class %s' % (r['word'], r['class']))
        out.append(r)
    return out


def laws(data):
    seen, out = set(), []
    for r in data['laws']:
        once(seen, r['id'], 'law')
        sourced(r, data.get('sources', {}), 'law ' + r['id'])
        if r['id'] not in LAWS:
            raise Bad('unknown law %s' % r['id'])
        if not r['value'] > 0:
            raise Bad('law %s: value %r' % (r['id'], r['value']))
        out.append(r)
    if seen != set(LAWS):
        raise Bad('laws missing: %s' % ', '.join(sorted(set(LAWS) - seen)))
    v = {r['id']: r['value'] for r in out}
    for a, b in (('home_min_m2', 'home_max_m2'), ('back_min_m', 'back_max_m'), ('row_gap_m', 'side_max_m'), ('gate_w_m', 'panel_m')):
        if not v[a] < v[b]:
            raise Bad('laws out of order: %s, %s' % (a, b))
    if v['block_habit'] > 1:
        raise Bad('law block_habit is a chance')
    return out


def shares(data):
    facts, seen, share, fact = place_facts(), set(), [], []
    for r in data['shares']:
        ask, opt = r['ask'], r['options']
        once(seen, ask, 'share')
        sourced(r, data.get('sources', {}), 'share ' + ask)
        if ask not in ASKS:
            raise Bad('share %s: nobody reads it' % ask)
        if any(not 0 <= p <= 1 for p in opt.values()):
            raise Bad('share %s: a chance is outside 0 to 1' % ask)
        if ask == 'home.fence_kind':
            if set(opt) != set(FENCE):
                raise Bad('share %s needs exactly %s' % (ask, ', '.join(FENCE)))
            if abs(sum(opt.values()) - 1) > 0.001:
                raise Bad('share %s sums to %.4f, not 1' % (ask, sum(opt.values())))
        elif list(opt) != ['yes']:
            raise Bad('share %s is a yes/no question' % ask)
        share += [(ask, o, p, r['source']) for o, p in opt.items()]
        for o, fs in r.get('facts', {}).items():
            if o not in opt:
                raise Bad('share %s: facts for the unknown option %s' % (ask, o))
            for f, t in fs.items():
                if f not in facts:
                    raise Bad('share %s: no such place fact %s' % (ask, f))
                if not t >= 0:
                    raise Bad('share %s: times %r' % (ask, t))
                fact.append((ask, o, f, t))
        if (ask in BY_AREA) != ('areas' in r):
            raise Bad('share %s: %s' % (ask, 'every state needs its own number' if ask in BY_AREA else 'nobody expects areas here'))
        given = set()
        for a in r.get('areas', []):
            mix = a['mix'] if 'mix' in a else {'yes': a['yes']}
            if set(mix) != set(opt) or any(not 0 <= p <= 1 for p in mix.values()) or len(mix) > 1 and abs(sum(mix.values()) - 1) > 0.001:
                raise Bad('share %s: the numbers for %s' % (ask, a['in']))
            for code in a['in'].split():
                once(given, code, 'share %s: area' % ask)
                fact += [(ask, o, 'area:' + code, round(p / opt[o], 6)) for o, p in mix.items()]
        if 'areas' in r and given != area_codes():
            raise Bad('share %s: areas missing or unknown: %s' % (ask, ' '.join(sorted(given ^ area_codes()))))
    if seen != set(ASKS):
        raise Bad('shares missing: %s' % ', '.join(sorted(set(ASKS) - seen)))
    return share, fact


def draw_ok(draw, kinds, what):
    if draw.startswith('code:') and draw[5:] in CODE_DRAWS:
        return
    if draw.startswith('model:') and draw[6:] in kinds:
        return
    raise Bad('%s: nothing draws %r' % (what, draw))


def members(data, known, kinds):
    seen, out = set(), []
    for r in data['members']:
        i, c = r['id'], known.get(r['class'])
        sourced(r, data.get('sources', {}), 'member ' + i)
        if not c:
            raise Bad('member %s: no class %s' % (i, r['class']))
        if r['relation'] not in RELATIONS:
            raise Bad('member %s: unknown relation %s' % (i, r['relation']))
        if r['zone'] not in ZONES:
            raise Bad('member %s: unknown zone %s' % (i, r['zone']))
        if r['zone'] not in RELATIONS[r['relation']]:
            raise Bad('member %s: %s is not in the zone %s' % (i, r['relation'], r['zone']))
        if r['zone'] not in c['zones']:
            raise Bad('member %s: its class does not belong in the zone %s' % (i, r['zone']))
        if r['ask'] != '-' and r['ask'] not in ASKS:  # '-': always, where what it needs stands
            raise Bad('member %s: unknown ask %s' % (i, r['ask']))
        if r['needs'] not in ('-', 'fence') and r['needs'] not in seen:
            raise Bad('member %s needs %s, which does not come before it' % (i, r['needs']))
        if r['relation'] == 'near_member' and r['needs'] in ('-', 'fence'):
            raise Bad('member %s: near_member needs a member to stand by' % i)
        if not (r['min_back_m'] >= 0 and r['radius_m'] > 0 and r['count'] >= 1):
            raise Bad('member %s: a number is out of range' % i)
        draw_ok(r['draw'], kinds, 'member ' + i)
        once(seen, i, 'member')
        out.append(r)
    return out


def scenes(data, kinds):
    seen, out = set(), []
    for r in data['scenes']:
        i = r['id']
        once(seen, i, 'scene')
        sourced(r, data.get('sources', {}), 'scene ' + i)
        if not (r['weight'] > 0 and r['min_back_m'] >= 0 and r['needs'] in ('-', 'fence') and r['parts']):
            raise Bad('scene %s: a value is out of range' % i)
        for n, p in enumerate(r['parts']):
            draw, _, rel = p.partition('@')
            draw_ok(draw, kinds, 'scene ' + i)
            if rel not in RELATIONS or (n == 0) == (rel == 'near_member'):
                raise Bad('scene %s: unknown or misplaced relation %r' % (i, rel))
        out.append(r)
    return out


def nets(data):
    out = []
    for name, cl in NETS.items():
        n = data.get(name)
        if not n:
            out.append(['NET', name, '13', '16', str(len(cl)), '1', '0.5', '0'])
            continue
        if n['inputs'] != INPUTS or n['classes'] != cl:
            raise Bad('net %s: inputs or classes are not the contract\'s' % name)
        nh, no = n['n_hid'], len(cl)
        out.append(['NET', name, '13', str(nh), str(no), number(n['strength']), number(n['min_sure']), '1' if n['enabled'] else '0'])
        if not n['enabled']:
            if 'weights' in n:
                raise Bad('net %s is off and still carries weights' % name)
            continue
        w = n['weights']
        want = {'mean': 13, 'std': 13, 'train_share': no, 'w1': nh * 13, 'b1': nh, 'w2': no * nh, 'b2': no}
        if name == 'use':
            want.update(prior_yes=no, prior_no=no)
        if set(w) != set(want):
            raise Bad('net %s: fields %s' % (name, sorted(w)))
        out += [['NETV', name, 'inputs'] + INPUTS, ['NETV', name, 'classes'] + cl]
        for f, k in want.items():
            if len(w[f]) != k or not all(math.isfinite(v) for v in w[f]):
                raise Bad('net %s: %s must hold %d numbers' % (name, f, k))
            if f == 'std' and min(w[f]) <= 0 or f in ('train_share', 'prior_yes', 'prior_no') and abs(sum(w[f]) - 1) > 0.001:
                raise Bad('net %s: %s out of range' % (name, f))
            out.append(['NETV', name, f] + [weight(v) for v in w[f]])
    return out


def asset_kinds():
    """The kinds of carla.json, more.json (when it is there) and yard-objects.json."""
    carla = read(os.path.join(KNOW, 'assets', 'carla.json'))
    out = {'carla.json': set(carla['kinds']) | {e['kind'] for e in carla['entries']},
           'yard-objects.json': {o['kind'] for o in read(os.path.join(KNOW, 'yard-objects.json'))['objects']}}
    more = os.path.join(KNOW, 'assets', 'more.json')
    if os.path.exists(more):
        out['more.json'] = {e['kind'] for e in read(more)['entries']}
    props = os.path.join(KNOW, 'assets', 'world-props.json')
    if os.path.exists(props):
        out['world-props.json'] = {e['kind'] for e in read(props)['entries']}
    return out


def no_brands(lines):
    for l in lines:
        for word in re.split(r'[^a-z]+', '\t'.join(l).lower()):
            if word in BRANDS:
                raise Bad('a brand name: %s in %s' % (word, l[:3]))


def build(book, kinds=None):
    """(pack text, warnings); raises Bad when a rule is broken."""
    kinds = asset_kinds() if kinds is None else kinds
    every = set().union(*kinds.values())
    dash = lambda v: ','.join(v) or '-'
    cl = classes(book['classes'])
    known = {c['id']: c for c in cl}
    for k, c in FENCE.items():
        if c not in known or not known[c]['height_m'][0] > 0:
            raise Bad('the fence class %s must exist and have a height' % c)
    L = [['CLASS', c['id'], c['parent'], dash(c['stands_on']), dash(c['zones']), number(c['height_m'][0]), number(c['height_m'][1]), number(c['radius_m']), dash(c['flags'])] for c in cl]
    W = words(book['classes'], known)
    L += [['WORD', r['word'], r['class']] for r in W]
    L += [['LAW', r['id'], number(r['value']), r['source']] for r in laws(book['laws'])]
    share, fact = shares(book['shares'])
    L += [['SHARE', a, o, number(p), s] for a, o, p, s in share]
    L += [['FACT', a, o, f, number(t)] for a, o, f, t in fact]
    for r in members(book['relations'], known, every):
        L.append(['MEMBER', r['id'], r['class'], r['draw'], r['zone'], r['relation'], r['ask'], number(r['min_back_m']), r['needs'], number(r['radius_m']), number(r['count'])])
    for r in scenes(book['scenes'], every):
        L.append(['SCENE', r['id'], number(r['weight']), number(r['min_back_m']), r['needs'], ';'.join(r['parts'])])
    no_brands(L)
    L += nets(book['nets'])
    have = {r['word'][5:] for r in W if r['word'].startswith('kind:')}
    warn = []
    for f, ks in kinds.items():
        for k in sorted(ks - have):
            if f == 'yard-objects.json':
                raise Bad('yard-objects.json: the kind %s has no class' % k)
            warn.append('%s: the kind %s has no class yet; it works as before' % (f, k))
    text = '\n'.join('\t'.join(l) for l in [['SENSE', str(VERSION)]] + L + [['END', str(len(L))]]) + '\n'
    return text, warn


def main(argv):
    pack = os.path.join(SENSE, 'sense.pack.txt')
    try:
        text, warn = build(load())
    except (Bad, KeyError, TypeError, ValueError, OSError) as e:
        print('SENSE PACK REFUSED: %s: %s' % (type(e).__name__, e))
        return 1
    for w in warn:
        print('warning: ' + w)
    count = {}
    for l in text.splitlines():
        count[l.split('\t')[0]] = count.get(l.split('\t')[0], 0) + 1
    if '--check' in argv:
        try:
            with open(pack, encoding='utf-8', newline='') as f:
                old = f.read().replace('\r\n', '\n')
        except OSError:
            old = ''
        if old != text:
            print('sense.pack.txt is not what the JSON makes: run python lab/sense/py/pack.py')
            return 1
    else:
        with open(pack, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
    print('sense pack: ' + ', '.join('%d %s' % (v, k) for k, v in count.items() if k not in ('SENSE', 'END')))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
