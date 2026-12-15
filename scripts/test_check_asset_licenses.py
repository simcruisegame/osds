"""Tests of scripts/check-asset-licenses.py: build a small repository and break it one way at a time."""
import importlib.util
import json
import shutil
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('check_asset_licenses', HERE / 'check-asset-licenses.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


def write(root, rel, text):
    path = root / rel
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8')


class CheckAssetLicenses(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp())
        root = self.dir
        write(root, 'data/assets/licences.json', json.dumps({'asset_roots': ['data/art', 'Content'],
            'refused_models': [{'id': 'rip-12345678', 'uid': '12345678abcd', 'why': 'taken from another game'}], 'sources': [
            {'id': 'carla', 'licence': 'CC-BY-4.0', 'paths': ['Content/Carla/'], 'tracked': False, 'credit_file': 'licenses/CARLA.txt', 'credit_mentions': ['CARLA']},
            {'id': 'ph', 'licence': 'CC0-1.0', 'paths': ['data/art/cc0/polyhaven/'], 'forbid_tracked': ['data/art/cc0/'], 'credit_file': 'licenses/CARLA.txt', 'credit_mentions': []},
            {'id': 'mega', 'licence': 'Fab', 'paths': ['Content/ThirdParty/Megascans/'], 'tracked': False, 'local_only': True, 'credit_file': 'licenses/CARLA.txt', 'credit_mentions': []},
            {'id': 'own', 'licence': 'MIT', 'paths': ['data/art/own/'], 'tracked': True, 'credit_file': 'licenses/CARLA.txt', 'credit_mentions': []}]}))
        write(root, 'licenses/CARLA.txt', 'CARLA Static/Rock and Static/Fence')
        write(root, 'Credits.txt', 'CARLA')
        write(root, 'scripts/fetch-carla.ps1', "$GameFolders = @(\n    'Static/Rock', 'Static/Fence'\n)\n")
        write(root, 'data/carla/skip.json', json.dumps({'skip': [{'path': 'Static/Fence/Logo*', 'why': 'logo'}]}))
        write(root, 'data/knowledge/texture-manifest.json', json.dumps({'polyhaven': ['a'], 'ambientcg': ['B']}))
        write(root, 'data/assets/cc0-extras.json', json.dumps({'polyhaven': [], 'ambientcg': []}))
        self.manifest = {'assets': [
            {'provider': 'polyhaven', 'id': 'a', 'licence': 'CC0-1.0', 'files': [{'name': 'x.jpg', 'sha256': 'ab'}]},
            {'provider': 'ambientcg', 'id': 'B', 'licence': 'CC0-1.0', 'files': [{'name': 'y.jpg', 'sha256': 'cd'}]}]}
        write(root, 'data/assets/cc0-manifest.json', json.dumps(self.manifest))

    def tearDown(self):
        shutil.rmtree(self.dir)

    def run_check(self, files):
        return module.check(self.dir, files)

    def test_clean(self):
        self.assertEqual(self.run_check(['data/art/own/a.png', 'Content/Other.txt'][:1]), [])

    def test_asset_without_licence_entry_fails(self):
        errors = self.run_check(['data/art/mystery/a.png'])
        self.assertTrue(any('no licence entry' in e for e in errors), errors)

    def test_tracked_local_only_source_fails(self):
        errors = self.run_check(['Content/ThirdParty/Megascans/rock/a.uasset'])
        self.assertTrue(any('must not be tracked' in e for e in errors), errors)

    def test_uncredited_carla_folder_fails(self):
        write(self.dir, 'scripts/fetch-carla.ps1', "$GameFolders = @(\n    'Static/Rock', 'Static/Wall'\n)\n")
        errors = self.run_check([])
        self.assertTrue(any('Static/Wall' in e for e in errors), errors)

    def test_skipped_asset_in_catalogue_fails(self):
        write(self.dir, 'data/carla/props.json', json.dumps({'entries': [{'key': 'K', 'path': '/Game/Carla/Static/Fence/Logo01.Logo01'}]}))
        errors = self.run_check([])
        self.assertTrue(any('skip list' in e for e in errors), errors)

    def test_missing_cc0_set_fails(self):
        self.manifest['assets'].pop()
        write(self.dir, 'data/assets/cc0-manifest.json', json.dumps(self.manifest))
        errors = self.run_check([])
        self.assertTrue(any('ambientcg:B' in e for e in errors), errors)

    def test_unlisted_local_cc0_file_fails(self):
        write(self.dir, 'data/art/cc0/polyhaven/a/stray.jpg', 'x')
        errors = self.run_check([])
        self.assertTrue(any('stray.jpg' in e for e in errors), errors)

    def test_unknown_table_id_fails(self):
        write(self.dir, 'data/knowledge/materials.json', '{"library": ["ambientcg:Bricks076"]}')
        errors = self.run_check([])
        self.assertTrue(any('Bricks076' in e for e in errors), errors)

    def test_tracked_cc0_file_fails(self):
        self.assertTrue(any('must not be tracked' in e for e in self.run_check(['data/art/cc0/polyhaven/a/x.jpg'])))

    def test_refused_model_in_the_manifest_fails(self):
        for model in ({'id': 'rip-12345678'}, {'id': 'renamed', 'uid': '12345678abcd'}):
            write(self.dir, 'data/art/traffic/manifest.json', json.dumps({'models': [model]}))
            self.assertTrue(any('names refused model' in e for e in self.run_check([])), model)

    def test_refused_model_files_or_car_fail(self):
        self.assertTrue(any('refused model' in e for e in self.run_check(['data/art/own/rip-12345678/scene.bin'])))
        write(self.dir, 'data/cars/x.json', '{"model_scene": "data/art/traffic/rip-12345678/scene.gltf"}')
        self.assertTrue(any('data/cars/x.json' in e for e in self.run_check([])))

    def test_the_three_removed_models_stay_on_the_list(self):
        register = json.loads((HERE.parent / 'data' / 'assets' / 'licences.json').read_text(encoding='utf-8'))
        self.assertLessEqual({'c8-790c40cc', 'f150raptor18-096aa1ba', 'grandcherokee13-74686a75'}, {m['id'] for m in register['refused_models']})

    def test_non_cc0_set_fails(self):
        self.manifest['assets'][0]['licence'] = 'CC-BY-4.0'
        write(self.dir, 'data/assets/cc0-manifest.json', json.dumps(self.manifest))
        self.assertTrue(any('not CC0-1.0' in e for e in self.run_check([])))


if __name__ == '__main__':
    unittest.main()
