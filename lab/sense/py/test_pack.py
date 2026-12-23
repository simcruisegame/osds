"""Breaks the book in each way pack.py must refuse. python lab/sense/py/test_pack.py"""
import copy, unittest
import pack

BOOK, KINDS = pack.load(), pack.asset_kinds()


class Refuses(unittest.TestCase):
    def bad(self, change, why):
        b = copy.deepcopy(BOOK)
        change(b)
        with self.assertRaisesRegex(pack.Bad, why):
            pack.build(b, KINDS)

    def row(self, b, table, key, value, inner=None):
        return next(r for r in b[table][inner or table] if r[key] == value)

    def test_the_book_as_it_stands(self):
        text, _ = pack.build(copy.deepcopy(BOOK), KINDS)
        lines = text.splitlines()
        self.assertEqual(lines[0], 'SENSE\t1')
        self.assertEqual(lines[-1], 'END\t%d' % (len(lines) - 2))
        order = 'CLASS WORD LAW SHARE FACT MEMBER SCENE NET NETV'.split()
        seen = [order.index(l.split('\t')[0]) for l in lines[1:-1]]
        self.assertEqual([min(s, 7) for s in seen], sorted(min(s, 7) for s in seen))
        ids = [l.split('\t')[1] for l in lines if l.startswith('CLASS')]
        for i in ids:  # a class and all below it stand together, so "is a" is one range
            at = [n for n, j in enumerate(ids) if j == i or j.startswith(i + '.')]
            self.assertEqual(at, list(range(ids.index(i), ids.index(i) + len(at))))

    def test_missing_parent(self):
        self.bad(lambda b: b['classes']['classes'].remove(self.row(b, 'classes', 'id', 'line.fence')), 'missing parent')

    def test_loop(self):
        self.bad(lambda b: self.row(b, 'classes', 'id', 'line').update(parent='line.fence'), 'loop')

    def test_unknown_relation(self):
        self.bad(lambda b: self.row(b, 'relations', 'id', 'grill', 'members').update(relation='floating_over'), 'unknown relation')

    def test_unknown_zone(self):
        self.bad(lambda b: self.row(b, 'classes', 'id', 'plant').update(zones=['moon']), 'unknown zones')

    def test_unknown_and_missing_law(self):
        self.bad(lambda b: b['laws']['laws'].append({'id': 'gravity', 'value': 9.8, 'source': 'estimate'}), 'unknown law')
        self.bad(lambda b: b['laws']['laws'].pop(), 'laws missing')

    def test_mixture(self):
        self.bad(lambda b: self.row(b, 'shares', 'ask', 'home.fence_kind')['options'].update(board=0.9), 'sums to')

    PLACES = {(39.74, -104.99): 'CO', (40.76, -111.89): 'UT', (43.62, -116.2): 'ID', (37.94, -107.81): 'CO', (46.6, -112.0): 'MT', (61.2, -149.9): 'AK', (37.54, -77.44): 'VA', (36.85, -76.29): 'VA',
              (35.37, -119.02): 'C2S', (32.75, -117.13): 'C1S', (37.76, -122.48): 'C1N', (36.74, -119.79): 'C2N', (33.95, -117.4): 'C2S', (35.08, -106.65): 'NM', (31.76, -106.45): 'TXW', (30.27, -97.74): 'TX',
              (33.45, -112.07): 'AZ', (36.17, -115.14): 'NV', (41.88, -87.7): 'IL', (25.8, -80.25): 'FL', (44.05, -123.09): 'OR'}

    def test_places_have_their_state(self):
        for (lat, lon), want in self.PLACES.items():
            self.assertEqual(pack.area_fact(lat, lon), 'area:' + want, (lat, lon))

    def test_every_state_has_its_shares(self):
        text, _ = pack.build(copy.deepcopy(BOOK), KINDS)
        facts = {(f[1], f[3]) for f in (l.split('\t') for l in text.splitlines()) if f[0] == 'FACT'}
        for ask in ('home.back_fence', 'home.fence_front', 'home.fence_kind', 'home.condenser'):
            for code in pack.area_codes():
                self.assertIn((ask, 'area:' + code), facts)
        self.bad(lambda b: self.row(b, 'shares', 'ask', 'home.condenser')['areas'].pop(), 'area')

    def test_no_source(self):
        self.bad(lambda b: self.row(b, 'shares', 'ask', 'home.shed').pop('source'), 'no source')
        self.bad(lambda b: self.row(b, 'laws', 'id', 'panel_m').update(source='a friend'), 'not in the sources')

    def test_range(self):
        self.bad(lambda b: self.row(b, 'classes', 'id', 'line.fence').update(height_m=[3, 1]), 'out of order')

    def test_brand(self):
        self.bad(lambda b: b['classes']['words'].append({'word': 'kind:weber_grill', 'class': 'furniture.cooking.grill', 'source': 'estimate'}), 'brand')

    def test_unknown_fact(self):
        self.bad(lambda b: self.row(b, 'shares', 'ask', 'home.shed')['facts']['yes'].update({'region:atlantis': 2}), 'no such place fact')

    def test_new_kind(self):
        kinds = dict(KINDS, **{'carla.json': KINDS['carla.json'] | {'new_thing'}})
        self.assertTrue(any('new_thing' in w for w in pack.build(copy.deepcopy(BOOK), kinds)[1]))
        kinds = dict(KINDS, **{'yard-objects.json': KINDS['yard-objects.json'] | {'yard_new'}})
        with self.assertRaisesRegex(pack.Bad, 'yard_new'):
            pack.build(copy.deepcopy(BOOK), kinds)


if __name__ == '__main__':
    unittest.main()
