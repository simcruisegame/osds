"""Tests of scripts/tile-times.py. No game, no network."""
import contextlib
import importlib.util
import io
import re
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('tile_times', HERE / 'tile-times.py')
tt = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tt)

# The line the C++ test makes (OsdsTileTimesTests.cpp, OSDS.World.TileTimes); one test below holds the two together.
LINE = ('OSDS TILE v1 16_100_200 total=9130 queue=40 helper=610 parse=55 facts=120 photowait=3000 build=2990'
        ' [mask=100 roads=700 terrain=500 ribbons=300 buildings=600 markings=200 web=300 draw=200 grass=60 tops=30]'
        ' photo=1 a14=300 a16=400 sharp=500 history=20 wear=320 inbox=30 install=140 worst=13.5 collision=30 other=25'
        ' tris=177102 first=1 saved=0 late=0 pictures=550 work=62')


def log(at, text):
    return f'[2026.12.22-05.03.{at:02d}:500][  1]LogOsdsWorld: Display: {text}'


class TileTimes(unittest.TestCase):
    def run_on(self, lines, *args):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'game.log'
            path.write_text('\n'.join(lines), encoding='utf-8')
            said = io.StringIO()
            with contextlib.redirect_stdout(said):
                code = tt.main([str(path), *args])
            self.assertNotIn(folder, said.getvalue())  # a folder may hold a user name
            return code, said.getvalue()

    def test_same_line_as_the_game(self):
        source = (HERE.parent / 'Source/OSDS/Private/World/Tests/OsdsTileTimesTests.cpp').read_text(encoding='utf-8')
        said = ''.join(re.findall(r'TEXT\("(.*?)"\)', source[source.index('GOLDEN LINE'):source.index('END OF GOLDEN LINE')]))
        self.assertEqual(said, LINE)

    def test_reads_every_part(self):
        tiles, _, _ = tt.parse([log(1, LINE)])
        self.assertEqual(len(tiles), 1)
        for key in ['total', 'other', 'worst', 'work', 'tris'] + tt.PARTS + tt.BUILD + tt.FLAGS:
            self.assertIn(key, tiles[0])
        self.assertEqual(tiles[0]['total'] - sum(tiles[0][k] for k in tt.PARTS), tiles[0]['other'])
        self.assertEqual(tt.faults(tiles), [])

    def test_a_hole_is_told(self):
        code, said = self.run_on([log(1, LINE.replace('helper=610', 'helper=10'))])
        self.assertEqual(code, 1)
        self.assertIn('625 ms of 9130 are in no part', said)
        code, said = self.run_on([log(1, LINE.replace('roads=700', 'roads=100'))])
        self.assertEqual(code, 1)
        self.assertIn("the build's 2990", said)
        self.assertEqual(self.run_on([log(1, LINE.replace(' queue=40', ''))])[0], 1)

    def test_parts_that_overlap_are_told(self):
        self.assertEqual(self.run_on([log(1, LINE.replace('a16=400', 'a16=2400'))])[0], 1)

    def test_no_place_unless_asked(self):
        code, said = self.run_on([log(1, LINE)])
        self.assertEqual(code, 0)
        self.assertNotIn('16_100_200', said)
        self.assertIn('16_100_200', self.run_on([log(1, LINE)], '--tiles')[1])

    def test_empty_log(self):
        self.assertEqual(self.run_on(['nothing here'])[0], 2)

    def test_missing_log(self):
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            self.assertEqual(tt.main([str(HERE / 'no-such-game.log')]), 2)
        self.assertIn('no-such-game.log: cannot be read', said.getvalue())
        self.assertNotIn(str(HERE), said.getvalue())

    def test_ninth_tile_and_edges(self):
        old = 'Tile 1_2 seams with 2_2: 3 roads meet, worst step 0.4 cm at (5, 6) m, width 0.00 m apart; 1 road ends with no road across and 4 edges of roads along it, worst 9.9 cm at (1, 2) m; ground apart by up to 0.0 cm at (0, 0) m'
        new = old.replace('worst 9.9 cm', 'worst 1.0 cm') + '; sideways: middles up to 1.5 cm apart, paved edges up to 12.5 cm at (5, 6) m'
        lines = [log(1, 'Drive at A Place (1.0, 2.0): origin tile 1_2')] + [log(2 + i, LINE) for i in range(10)] + [log(20, old), log(20, new)]
        tiles, seams, ninth = tt.parse(lines)
        self.assertEqual((len(tiles), ninth), (10, [9.0]))
        self.assertEqual([s['height'] for s in seams], [9.9, 1.0])
        self.assertEqual([s['edge'] for s in seams], [None, 12.5])
        said = self.run_on(lines)[1]
        self.assertIn('2 edges, 1 over 2 cm in height, worst 9.9 cm', said)
        self.assertIn('paved edges up to 12.5 cm', said)
        self.assertNotIn('A Place', said)


if __name__ == '__main__':
    unittest.main()
