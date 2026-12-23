"""Writes lab/sense/golden/net.tsv: made-up buildings with the 13 inputs and the raw answers, so that Python and C++ can be
compared (the shared contract, part 6). No map data. Run it again after a new net."""
import json, math, os, struct
import numpy as np
import features
from tiles import area_centroid

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', 'golden', 'net.tsv')
NET = os.path.join(HERE, '..', '..', '..', 'data', 'knowledge', 'sense', 'net')
MASK = (1 << 64) - 1


def draw(gx, gy, word):
    """The seeded draw of the contract, part 3."""
    h = 14695981039346656037
    for b in struct.pack('<qq', gx, gy) + word.encode():
        h = ((h ^ b) * 1099511628211) & MASK
    h ^= h >> 33
    h = h * 0xff51afd7ed558ccd & MASK
    h ^= h >> 33
    h = h * 0xc4ceb9fe1a85ec53 & MASK
    h ^= h >> 33
    return (h >> 40) / 16777216


def home_draw(tile_x, tile_y, side, cx, cy, word):
    g = lambda t, c: math.floor((t + c / side) * 611.49622628 + .5)
    return draw(g(tile_x, cx), g(tile_y, cy), word)


def box(cx, cy, w, h, turn=0.0, flip=False):
    a = math.radians(turn)
    p = [(-w / 2, -h / 2), (w / 2, -h / 2), (w / 2, h / 2), (-w / 2, h / 2)]
    r = [(cx + x * math.cos(a) - y * math.sin(a), cy + x * math.sin(a) + y * math.cos(a)) for x, y in p]
    return r[::-1] if flip else r


def ell(cx, cy, w, h, flip=False):
    r = [(cx, cy), (cx + w, cy), (cx + w, cy + h * .4), (cx + w * .45, cy + h * .4), (cx + w * .45, cy + h), (cx, cy + h)]
    return r[::-1] if flip else r


def cases():
    rng = np.random.default_rng(13)
    street = []
    for i in range(9):  # two rows of homes with a garage behind each, turned a little
        for side in (0, 1):
            x, y = 90 + i * 19.7 + rng.uniform(-1, 1), 150 + side * 47.3 + rng.uniform(-1.5, 1.5)
            street.append((0, box(x, y, rng.uniform(8, 12), rng.uniform(10, 17), rng.uniform(-6, 6), i % 2 == 1)))
            street.append((0, box(x + 3.1, y + (26.4 if side else -26.4), rng.uniform(4, 7), rng.uniform(5.5, 8), rng.uniform(-6, 6), i % 3 == 1)))
    yield 'street', 468.37, street
    tri = [(200.25, 200.25), (250.25, 200.25), (230.25, 240.25)]  # two longest edges, both 50 m, not square to each other
    square = [(100.5, 100.5), (112.5, 100.5), (112.5, 112.5), (100.5, 112.5)]
    yield 'equal_longest', 500.0, [(0, tri), (0, tri[1:] + tri[:1]), (0, [(x + 90, y) for x, y in tri[::-1]]), (0, square), (0, [(x + 31.25, y) for x, y in square[::-1]])]
    yield 'windings', 480.0, [(0, ell(120.3, 220.1, 14.2, 18.6)), (0, ell(180.3, 220.1, 14.2, 18.6, True)), (0, box(150.7, 300.2, 9.1, 13.3, 31)), (0, box(230.7, 300.2, 9.1, 13.3, 31, True))]
    yield 'lone', 455.5, [(0, box(211.3, 198.7, 11.4, 15.9, 12))]
    yield 'lone_at_corner', 455.5, [(0, box(6.3, 7.1, 9.4, 11.9))]
    edge = [(0, box(10.2 + 0 * i, 40.3 + i * 24.6, 9.5, 13.1, 3 * i)) for i in range(8)]
    # not counted as neighbours: a centre off the tile, a floating part, a kiosk under 8 m2
    edge += [(0, box(-2.6, 88.4, 12.2, 14.1)), (3.2, box(31.3, 90.2, 10.1, 10.2)), (0, box(29.4, 61.7, 2.1, 3.1))]
    yield 'tile_edge', 520.25, edge
    town = [(0, box(rng.uniform(20, 440), rng.uniform(20, 440), rng.uniform(15, 60), rng.uniform(12, 45), rng.uniform(0, 90), bool(i % 2))) for i in range(45)]
    yield 'town', 463.9, town
    farm = [(0, box(300.4, 220.6, 11.2, 16.4, 20)), (0, box(341.8, 251.2, 14.7, 31.3, 24)), (0, box(362.1, 201.9, 7.8, 9.9, 5)), (0, box(287.6, 262.3, 3.9, 4.4, 40)), (0, box(330.2, 180.1, 5.1, 58.4, 71))]
    yield 'farm', 611.0, farm
    mixed = [(0, (ell if i % 5 == 0 else box)(rng.uniform(5, 420), rng.uniform(5, 420), rng.uniform(4, 22), rng.uniform(5, 28))) for i in range(100)]
    yield 'mixed', 430.12, mixed


def main():
    nets = {}
    for n in ('use', 'roof'):
        p = os.path.join(NET, n + '.json')
        if os.path.exists(p):
            with open(p, encoding='utf-8') as f:
                d = json.load(f)
            if d['enabled']:
                nets[n] = {k: np.array(v) for k, v in d['weights'].items()}
    L, count = ['# Made-up buildings, no map data. Written by lab/sense/py/golden.py.'], 0
    for name, side, B in cases():
        rings = [np.round(np.array(r), 2) for _, r in B]
        F = features.of_tile(rings, [m for m, _ in B], side)
        L.append('T\t%s\t%s' % (name, side))
        L += ['B\t%s\t%d\t%s\t%s' % (name, i, m, ';'.join('%.2f,%.2f' % tuple(p) for p in r)) for i, ((m, _), r) in enumerate(zip(B, rings))]
        L += ['F\t%s\t%d\t%s' % (name, i, '\t'.join('%.6f' % v for v in f)) for i, f in enumerate(F)]
        for n, w in nets.items():
            L += ['P\t%s\t%d\t%s\t%s' % (name, i, n, '\t'.join('%.6f' % v for v in q)) for i, q in enumerate(features.forward(w, F))]
        count += len(B)
    words = 'home.back_fence home.fence_kind order wall_law home.shed scene'.split()
    for i, (x, y, side) in enumerate(((18674, 25376, 484.75), (10443, 23445, 428.5990), (4342, 28883, 571.4), (20351, 23732, 437.06), (0, 0, 611.49622628))):
        for j, w in enumerate(words):
            cx, cy = round(13.37 + 61.21 * j + 7.7 * i, 2), round(401.93 - 55.13 * j, 2)
            L.append('H\t%d\t%d\t%s\t%s\t%s\t%s\t%.6f' % (x, y, side, cx, cy, w, home_draw(x, y, side, cx, cy, w)))
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(L) + '\n')
    print(count, 'buildings,', len(L), 'lines, nets:', ', '.join(nets) or 'none')


if __name__ == '__main__':
    main()
