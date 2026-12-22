"""Tests of scripts/carla-asset-map.py's rows for sidewalk pieces, and of the written map. No network, no Unreal."""
import importlib.util
import json
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('carla_asset_map', HERE / 'carla-asset-map.py')
script = importlib.util.module_from_spec(spec)
spec.loader.exec_module(script)
ENTRIES = json.loads((HERE.parent / 'data/knowledge/assets/carla.json').read_text(encoding='utf-8'))['entries']
FLAT = {'litter', 'kerb_bags'}


def row(kind, size):
    return script.make_entry('/Game/Carla/Test/SM_Test.SM_Test', kind, script.KINDS[kind], {'size_m': size})


class StreetShadows(unittest.TestCase):
    def test_small_upright_pieces_throw_a_near_shadow(self):
        for kind in ('planter', 'sidewalk_bin', 'sidewalk_bench', 'sidewalk_bollard'):
            e = row(kind, [0.8, 0.8, 1.0])
            self.assertTrue(e['shadow'], kind)
            self.assertLessEqual(e['shadow_m'], 30, kind)

    def test_what_lies_flat_or_stands_elsewhere_still_goes_without(self):
        for kind in ('litter', 'kerb_bags', 'cone', 'pallet'):
            self.assertFalse(row(kind, [0.4, 0.4, 0.7])['shadow'], kind)

    def test_the_written_map_says_the_same(self):
        seen = 0
        for e in ENTRIES:
            if (e.get('place') or {}).get('where') in ('sidewalk', 'frontage') and e['kind'] not in FLAT:
                seen += 1
                self.assertTrue(e['shadow'] and 0 < e['shadow_m'] <= 30, e['key'])
        self.assertGreaterEqual(seen, 4)


if __name__ == '__main__':
    unittest.main()
