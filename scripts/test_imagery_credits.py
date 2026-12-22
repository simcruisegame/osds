"""Tests of scripts/imagery-credits.py and of the plan in scripts/probe-imagery.py. No network."""
import contextlib
import copy
import importlib.util
import io
import json
import shutil
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent


def load(name):
    spec = importlib.util.spec_from_file_location(name.replace('-', '_'), HERE / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


credits, probe = load('imagery-credits'), load('probe-imagery')
SOURCES = json.loads((HERE.parent / credits.LIST).read_text(encoding='utf-8'))['sources']


class Credits(unittest.TestCase):
    def test_every_row_is_sound_and_credited(self):
        self.assertEqual(credits.faults(SOURCES), [])
        page = (HERE.parent / credits.PAGE).read_text(encoding='utf-8')
        for s in SOURCES:
            self.assertIn(s['credit'], page, s['id'])
            self.assertIn(s['licenceUrl'], page, s['id'])
            self.assertIn(s.get('notice', ''), page, s['id'])

    def test_indiana_first(self):
        self.assertEqual(SOURCES[0]['id'], 'in_current')

    def test_faults_are_found(self):
        for change, word in (({'credit': ''}, 'credit'), ({'licenceUrl': 'http://x'}, 'https'), ({'access': 'ftp'}, 'access'), ({'test': [0, 0]}, 'inside'),
                             ({'endpoint': 'https://x/{xmin}'}, '{ymin}'), ({'id': 'In Current'}, 'small letters'), ({'licence': 'CC BY 4.0'}, 'CC BY')):
            row = copy.deepcopy(SOURCES[0])
            row.update(change)
            self.assertTrue(any(word in f for f in credits.faults([row])), change)
        self.assertTrue(any('twice' in f for f in credits.faults([SOURCES[0], SOURCES[0]])))

    def test_a_new_row_must_reach_the_page(self):
        root = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, root)
        (root / 'data/imagery').mkdir(parents=True)
        row = dict(SOURCES[0], id='new_state', credit='New State GIS')
        (root / credits.LIST).write_text(json.dumps({'sources': [row]}), encoding='utf-8')
        (root / credits.PAGE).write_text('a\n%s\n%s\nb\n' % (credits.START, credits.END), encoding='utf-8')
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(credits.main(['--check', '--root', str(root)]), 1)
            self.assertEqual(credits.main(['--root', str(root)]), 0)
            self.assertEqual(credits.main(['--check', '--root', str(root)]), 0)
        text = (root / credits.PAGE).read_text(encoding='utf-8')
        self.assertIn('New State GIS', text)
        self.assertTrue(text.startswith('a\n') and text.endswith('\nb\n'))


class Plan(unittest.TestCase):
    def test_the_requests_of_every_row(self):
        for s in SOURCES:
            x, y = probe.tile_of(*s['test'])
            size = probe.picture_size(s, y)
            urls, piece = probe.plan(s, x, y, size)
            self.assertIn(size, (2048, 4096), s['id'])
            if s['access'].endswith('_index'):
                continue
            self.assertEqual(len(urls) * piece * piece, size * size, s['id'])
            self.assertFalse(any('{' in u or '}' in u for u in urls), s['id'])
            self.assertTrue(all(u.startswith('https://') for u in urls))
            if 'maxPicture' in s:
                self.assertLessEqual(piece, min(s['maxPicture']), s['id'])

    def test_indianapolis(self):
        x, y = probe.tile_of(*SOURCES[0]['test'])
        self.assertEqual((x, y, probe.picture_size(SOURCES[0], y)), (17083, 24865, 4096))

    def test_picture_heads(self):
        self.assertEqual(probe.picture_pixels(b'\xff\xd8\xff\xe0\x00\x04ab\xff\xc0\x00\x11\x08\x10\x00\x08\x00' + b'0' * 9), (2048, 4096))
        self.assertEqual(probe.picture_pixels(b'\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR\x00\x00\x01\x00\x00\x00\x02\x00'), (256, 512))
        self.assertIsNone(probe.picture_pixels(b'{"error":1}'))


if __name__ == '__main__':
    unittest.main()
