"""The race cars' models as mended by authoring/cars/fix_race_shells.py: no cage tube in the open air, no lining through
the paint. Reads only the bounds in scene.gltf. Fails on the 4.3 models."""
import json
import os
import unittest

TRAFFIC = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'data', 'art', 'traffic')


def bounds(folder, node, material=None):
    with open(os.path.join(TRAFFIC, folder, 'scene.gltf'), encoding='utf-8') as f:
        j = json.load(f)
    lo, hi = [1e9] * 3, [-1e9] * 3
    for n in j['nodes']:
        if n.get('name') != node:
            continue
        for p in j['meshes'][n['mesh']]['primitives']:
            if material and j['materials'][p['material']]['name'] != material:
                continue
            a = j['accessors'][p['attributes']['POSITION']]
            lo = [min(x, y) for x, y in zip(lo, a['min'])]
            hi = [max(x, y) for x, y in zip(hi, a['max'])]
    assert lo[0] < hi[0], (folder, node)
    return lo, hi


class RaceShells(unittest.TestCase):
    def test_cage_is_inside(self):
        # The GT car's roof is 0.96 to 1.03 m high over the cage; the prototype keeps only the bar under its dash.
        self.assertLess(bounds('gt1-9231bfaf', 'cab_cage')[1][1], 0.95)
        self.assertLess(bounds('prototype-8f711f4d', 'cab_cage')[1][1], 0.65)

    def test_lining_is_under_the_paint(self):
        for car in ('stockcar-1154e18c', 'nextgenstock-1154e18c'):
            (paint_lo, paint_hi), (lo, hi) = bounds(car, 'body', 'sc_body'), bounds(car, 'body_inside', 'sc_metal2')
            for k in (0, 2):  # both sides, nose and tail
                self.assertGreater(lo[k] - paint_lo[k], 0.006, (car, k))
                self.assertGreater(paint_hi[k] - hi[k], 0.006, (car, k))


if __name__ == '__main__':
    unittest.main()
