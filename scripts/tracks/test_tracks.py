"""Offline checks of the track tools and data:
  uv run --no-project --with shapely python scripts/tracks/test_tracks.py
"""
import json, math, os, sys, unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import card, curate, surface_key  # noqa: E402

TRACKS = json.load(open(os.path.join(card.ROOT, 'data', 'tracks', 'tracks.json'), encoding='utf-8'))['tracks']


def way(i, nodes, at, **tags):
    return dict(type='way', id=i, nodes=nodes, tags=dict(highway='raceway', **tags), geometry=[dict(lat=at[n][0], lon=at[n][1]) for n in nodes])


# A square 1-2-3-4 with a short cut 2-5-4 through its middle.
AT = {1: (40.0, -86.0), 2: (40.0, -85.99), 3: (40.01, -85.99), 4: (40.01, -86.0), 5: (40.005, -85.995), 9: (40.02, -86.0)}


def course_m(t):
    c = t.get('course') or t['loop']
    return sum(math.hypot((b[1] - a[1]) * 111320 * math.cos(math.radians(a[0])), (b[0] - a[0]) * 110574) for a, b in zip(c, c[1:] + c[:1]))


class Route(unittest.TestCase):
    def test_takes_the_branch_the_node_is_on(self):
        ways = [way(1, [1, 2, 3, 4, 1], AT, oneway='yes'), way(2, [2, 5, 4], AT, oneway='yes')]
        self.assertEqual(curate.route(ways, [1, 2, 4]), [AT[n] for n in (2, 5, 4, 1)])
        self.assertEqual(curate.route(ways, [1, 2, 3, 4]), [AT[n] for n in (2, 3, 4, 1)])

    def test_never_bridges_a_gap_or_runs_against_a_one_way(self):
        with self.assertRaises(ValueError):
            curate.route([way(1, [1, 2, 3], AT, oneway='yes')], [1, 3])
        with self.assertRaises(ValueError):
            curate.route([way(1, [1, 2, 3, 4, 1], AT, oneway='yes')], [1, 4, 2])


class Data(unittest.TestCase):
    def test_courses_agree_with_the_published_length(self):  # the limits of OSDS.World.Tracks.Data
        for t in TRACKS:
            if t['kind'] != 'street':
                limit = 0.05 if t['kind'] == 'oval' else 0.035 if t['id'] == 'birmingham' else 0.03
                self.assertLess(abs(course_m(t) / 1609.344 / t['length_mi'] - 1), limit, t['id'])

    def test_start_is_on_the_course_and_faces_along_it(self):
        for t in TRACKS:
            if t['id'] not in curate.ROUTES:
                continue
            c = t['course']
            kx = 111320 * math.cos(math.radians(c[0][0]))
            self.assertLess(math.hypot((c[0][1] - t['start'][1]) * kx, (c[0][0] - t['start'][0]) * 110540), 5.0, t['id'])
            ahead = math.degrees(math.atan2((c[1][1] - c[0][1]) * kx, (c[1][0] - c[0][0]) * 110540)) % 360
            self.assertLess(abs((ahead - t['bearing'] + 180) % 360 - 180), 10.0, t['id'])

    def test_no_start_line_lies_in_a_turn(self):
        self.assertEqual([f for t in TRACKS if t['kind'] != 'street' and (f := curate.line_fault(t))], [])
        # The old lines of batch 2 (2026-12-21) must fail it.
        old = dict(bristol=(36.514264, -82.256725), texas=(33.038514, -97.283784), phoenix=(33.375431, -112.313258), talladega=(33.566075, -86.071111))
        for t in TRACKS:
            if t['id'] in old:
                self.assertIsNotNone(curate.line_fault(dict(t, start=old[t['id']])), t['id'])
            if t['id'] in curate.CURVED_FRONT:  # a bowed front is allowed, a turn is not
                loop = t['loop']
                self.assertTrue(any(curate.line_fault(dict(t, start=p)) for p in loop), t['id'])

    def test_named_lines_are_in_the_file(self):
        for t in TRACKS:
            if t['id'] in curate.OVAL_STARTS:
                lat, lon = curate.OVAL_STARTS[t['id']]
                self.assertLess(math.hypot((lon - t['start'][1]) * 111320 * math.cos(math.radians(lat)), (lat - t['start'][0]) * 110540), 3.0, t['id'])
            self.assertEqual(t.get('bank_at'), list(curate.BANK_AT[t['id']]) if t['id'] in curate.BANK_AT else None, t['id'])

    def test_a_pit_lane_round_the_whole_lap_is_no_guide(self):
        # A stadium oval whose pit lane rings the lap: its line must still be on a straight.
        def ring(half, radius):
            pts = [(-half + 2 * half * k / 10, -radius) for k in range(11)]
            pts += [(half + radius * math.cos(a), radius * math.sin(a)) for a in (math.pi * (k / 12 - 0.5) for k in range(1, 12))]
            pts += [(-x, -y) for x, y in pts]
            return pts + pts[:1]
        at = lambda pts: [dict(lat=36.5 + y / 110540, lon=-82.25 + x / (111320 * math.cos(math.radians(36.5)))) for x, y in pts]
        pit = ring(60, 60)
        pit = pit[15:-1] + pit[:16]  # so that its middle lies in a turn
        a = curate.analyse([dict(tags=dict(name='Oval'), geometry=at(ring(60, 75))), dict(tags=dict(name='Pit Lane'), geometry=at(pit))], 36.5, -82.25, True)
        self.assertLess(curate.bend_at(a['loop'], *a['start'], 50.0)[0], 5.0)

    def test_bundled_surfaces_match_their_tracks(self):
        rows = json.load(open(os.path.join(card.ROOT, 'data', 'tracks', 'surfaces.json'), encoding='utf-8'))['tracks']
        for t in TRACKS:
            if 'bank_turn_deg' in t:
                self.assertEqual(surface_key.key(t, surface_key.version()), rows[t['id']]['key'], t['id'])


class Names(unittest.TestCase):
    def test_a_track_is_called_by_its_city_and_state(self):
        for t in TRACKS:
            made = curate.named(t)
            for key in ('name', 'place', 'old_names', 'old_words', 'old_starts'):
                self.assertEqual(t[key], made[key], t['id'])
            self.assertIn(t['name'], (t['place'], t['place'] + ' (oval)', t['place'] + ' (road course)'))
        self.assertEqual(len({t['name'] for t in TRACKS}), len(TRACKS))

    def test_old_names_are_hashes_and_name_one_track_each(self):
        self.assertEqual(curate.name_hash("Otto's  Speed-Way, 2"), curate.name_hash('otto s speed way 2'))
        self.assertEqual(curate.name_hash('a'), 'af63dc4c8601ec8c')  # FNV-1a's published test value
        whose = {}
        for t in TRACKS:
            for h in t['old_names'] + t['old_words'] + t.get('old_ids', []):
                self.assertTrue(len(h) == 16 and int(h, 16), t['id'])
                self.assertEqual(whose.setdefault(h, t['id']), t['id'])


class Surfaces(unittest.TestCase):
    def test_every_track_has_a_surface_and_says_how_it_knows(self):
        self.assertEqual(len(TRACKS), 36)
        for t in TRACKS:
            self.assertIn(t['surface'], ('asphalt', 'concrete', 'mixed'), t['id'])
            self.assertIn('repave_year', t, t['id'])
            self.assertTrue(t['repave_year'] is None or 1950 < t['repave_year'] < 2030, t['id'])
            self.assertTrue(t['surface_sources'] or t.get('surface_note'), t['id'])

    def test_the_concrete_tracks(self):
        by = {t['id']: t for t in TRACKS}
        for tid in ('bristol', 'dover', 'nashville'):
            self.assertEqual(by[tid]['surface'], 'concrete', tid)
        self.assertEqual(by['martinsville']['surface'], 'mixed')
        self.assertTrue(by['martinsville']['concrete']['turns'])
        self.assertEqual(by['sebring']['surface'], 'mixed')
        self.assertGreater(len(by['sebring']['concrete'].get('sections', [])), 0)
        self.assertEqual(by['daytona']['surface'], 'asphalt')

    def test_concrete_sections_leave_out_pit_lanes(self):
        ways = [way(1, [1, 2], AT, surface='concrete'), way(2, [2, 3], AT, surface='concrete', name='Pit Lane'), way(3, [3, 4], AT)]
        self.assertEqual(curate.concrete_sections(ways), [[[40.0, -86.0], [40.0, -85.99]]])


class Cards(unittest.TestCase):
    def test_every_card_says_how_it_knows(self):
        for t in TRACKS:
            c = json.load(open(os.path.join(card.OUT, t['id'] + '.json'), encoding='utf-8'))
            self.assertEqual(list(c['facts']), card.FACTS + ['races'], t['id'])
            self.assertIn('OpenStreetMap', c['licence'])
            for name, f in c['facts'].items():
                self.assertIn(f['know'], ('measured', 'published', 'mapped', 'inferred', 'missing'), f"{t['id']} {name}")
                self.assertEqual(f['know'] != 'missing', 'source' in f, f"{t['id']} {name}")
            self.assertNotIn('"name"', json.dumps(c), f"{t['id']}: names can be sponsors' and are not kept")

    def test_a_name_is_a_hint_not_a_fact(self):
        self.assertEqual(card.role_use({'building': 'yes', 'name': 'Infield Care Center'}), ('medical', 'inferred'))
        self.assertEqual(card.role_use({'building': 'grandstand'}), ('grandstand', 'mapped'))
        self.assertEqual(card.role_use({'building': 'yes'}), ('', ''))


if __name__ == '__main__':
    unittest.main()
