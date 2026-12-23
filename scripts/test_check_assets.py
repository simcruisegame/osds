"""Tests of data/knowledge/assets/more.json, world-props.json and scripts/check-assets.py. No network, no Unreal."""
import importlib.util
import json
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('check_assets', HERE / 'check-assets.py')
script = importlib.util.module_from_spec(spec)
spec.loader.exec_module(script)
MORE = script.rows(script.MORE)
PROPS = script.rows(script.PROPS)
MAP = json.loads((HERE.parent / 'data/knowledge/assets/carla.json').read_text(encoding='utf-8'))
UNUSABLE = {a['path'] for a in MAP['assets'] if a['status'] == 'unusable'}
WHERES = {'sidewalk', 'frontage', 'behind_walk', 'verge', 'wall_line'}


class More(unittest.TestCase):
    def test_every_model_is_a_file(self):
        bad, checked, _ = script.problems()
        self.assertEqual(bad, [])
        self.assertGreater(checked, 15)

    def test_a_missing_model_is_found(self):
        self.assertFalse(script.asset_file('/Game/Carla/Static/SM_NotThere.SM_NotThere').is_file())

    def test_rows_say_where_and_how_big(self):
        for e in MORE:
            p = e['place']
            self.assertIn(p['where'], WHERES, e['key'])
            self.assertLessEqual(set(p['places']), set(MAP['places'] if isinstance(MAP['places'][0], str) else [x['place'] for x in MAP['places']]), e['key'])
            self.assertGreater(p['radius_m'], 0, e['key'])
            if p['where'] == 'wall_line':
                self.assertGreater(p['length_m'], 0.5, e['key'])
            else:
                self.assertGreater(p['per_100m'], 0, e['key'])
                self.assertTrue(e['shadow'] and 0 < e['shadow_m'] <= 30, e['key'])

    def test_nothing_the_map_calls_unusable(self):
        for e in MORE:
            self.assertNotIn(e['path'], UNUSABLE)

    def test_the_kinds_are_new(self):
        # A kind of the older lists would mix with their rules.
        old = {e['kind'] for n in script.LISTS[:2] for e in script.rows(n)}
        self.assertEqual(old & {e['kind'] for e in MORE}, set())


class WorldProps(unittest.TestCase):
    def test_every_row_loads_late_and_has_a_far_limit(self):
        self.assertEqual(len({e['key'] for e in PROPS}), 29)
        for e in PROPS:
            self.assertTrue(e['late'] and e['furniture'], e['key'])
            self.assertTrue(80 <= e['cull_m'] <= 320, e['key'])
            self.assertTrue(e['shadow'] and 0 < e['shadow_m'] <= (60 if e['kind'] in ('pasture_cow', 'roadside_boulder') else 20), e['key'])
            far = [l['from_m'] for l in e.get('lods', [])]
            self.assertEqual(far, sorted(set(far)), e['key'])
            self.assertTrue(all(0 < f < e['cull_m'] for f in far), e['key'])
            self.assertEqual(bool(e.get('boxes_cm')), e['collide'], e['key'])

    def test_boulders_are_sunk_and_out_in_the_country(self):
        rocks = [e for e in PROPS if e['kind'] == 'roadside_boulder']
        self.assertEqual(len(rocks), 6)
        for e in rocks:
            self.assertLess(e['place']['z_offset_m'], 0, e['key'])
            self.assertEqual((e['place']['where'], e['place']['places']), ('roadside', ['rural']), e['key'])

    def test_no_row_strews_animals(self):
        # Cows are stood by OsdsWorldProps in pastures only, dogs by World Sense in fenced yards only.
        for e in PROPS:
            if e['kind'] in ('pasture_cow', 'yard_dog'):
                self.assertNotIn('place', e, e['key'])

    def test_the_kinds_are_new(self):
        old = {e['kind'] for n in script.LISTS[:3] for e in script.rows(n)}
        self.assertEqual(old & {e['kind'] for e in PROPS}, set())


if __name__ == '__main__':
    unittest.main()
