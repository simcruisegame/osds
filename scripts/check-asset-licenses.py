"""Fail when an asset has no licence entry (fast tier, no network, no Unreal).

Reads data/assets/licences.json (the register) and checks, against the repository at --root:
  1. every tracked file under an asset root belongs to one register source (by path prefix);
  2. every source has a licence, a credit file that exists, and its credit names appear in Credits.txt
     or the credit file;
  3. a source marked tracked=false or local_only has no tracked file (Megascans, CARLA, CC0 caches);
  4. every folder scripts/fetch-carla.ps1 fetches sits under Static/ and is named in licenses/CARLA.txt
     (a single package by its name or folder), and data/carla/skip.json is well formed;
  5. data/carla/props.json names no skipped CARLA asset;
  6. data/assets/cc0-manifest.json lists every Poly Haven and ambientCG id the texture manifest and
     cc0-extras.json want, each CC0-1.0 with a SHA-256 for every file;
  7. a local data/art/cc0 folder holds nothing the manifest does not list;
  8. no model of the register's refused_models (taken from other games, issue 211) is tracked, or named by id or
     Sketchfab uid in the traffic manifest, a car file or CarPresentation.json.
Run: python -I scripts/check-asset-licenses.py [--root DIR]
"""
import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

REASONS = {'logo', 'source', 'scope'}


def load(path):
    return json.loads(path.read_text(encoding='utf-8'))


def tracked_files(root):
    out = subprocess.run(['git', '-C', str(root), 'ls-files', '-z'], capture_output=True, check=True).stdout
    return [p for p in out.decode('utf-8').split('\0') if p]


def carla_folders(root):
    text = (root / 'scripts' / 'fetch-carla.ps1').read_text(encoding='utf-8')
    block = re.search(r'\$GameFolders = @\((.*?)\n\)', text, re.S)
    return re.findall(r"'(Static/[^']+)'", block.group(1)) if block else []


def carla_files(root):
    """The single packages fetch-carla.ps1 fetches ($GameFiles)."""
    text = (root / 'scripts' / 'fetch-carla.ps1').read_text(encoding='utf-8')
    block = re.search(r'\$GameFiles = @\((.*?)\n\)', text, re.S)
    return re.findall(r"'((?:Static|Blueprints)/[^']+)'", block.group(1)) if block else []


def covered(path, sources):
    for source in sources:
        for prefix in source['paths']:
            if path == prefix or (prefix.endswith('/') and path.startswith(prefix)):
                return source
    return None


def check(root, files=None):
    errors = []
    register = load(root / 'data' / 'assets' / 'licences.json')
    sources = register['sources']
    files = tracked_files(root) if files is None else files

    for source in sources:
        name = source.get('id', '?')
        if not source.get('licence') or not source.get('paths'):
            errors.append(f'source {name}: licence and paths are required')
        credit = root / source.get('credit_file', '')
        if not source.get('credit_file') or not credit.is_file():
            errors.append(f"source {name}: credit file {source.get('credit_file')} is missing")
            continue
        text = (root / 'Credits.txt').read_text(encoding='utf-8') + credit.read_text(encoding='utf-8', errors='replace')
        for needle in source.get('credit_mentions', []):
            if needle not in text:
                errors.append(f'source {name}: Credits.txt and {source["credit_file"]} never mention "{needle}"')

    roots = tuple(r.rstrip('/') + '/' for r in register['asset_roots'])
    for path in files:
        if not path.startswith(roots):
            continue
        source = covered(path, sources)
        if source is None:
            errors.append(f'{path}: no licence entry in data/assets/licences.json')
        elif source.get('tracked') is False or source.get('local_only') or any(path.startswith(f) for f in source.get('forbid_tracked', [])):
            errors.append(f'{path}: source {source["id"]} must not be tracked by git')

    refused = register.get('refused_models', [])
    for model in refused:
        for path in files:
            if f"/{model['id']}/" in path:
                errors.append(f"{path}: refused model {model['id']} ({model['why']})")
    data = [root / 'data' / 'art' / 'traffic' / 'manifest.json', root / 'Content' / 'Vehicles' / 'CarPresentation.json']
    for file in data + sorted((root / 'data' / 'cars').glob('*.json')):
        text = file.read_text(encoding='utf-8') if file.is_file() else ''
        for model in refused:
            if model['id'] in text or model['uid'] in text:
                errors.append(f"{file.relative_to(root).as_posix()}: names refused model {model['id']} ({model['why']})")

    skip = load(root / 'data' / 'carla' / 'skip.json')['skip']
    for entry in skip:
        if entry.get('why') not in REASONS or not entry.get('path', '').startswith('Static/'):
            errors.append(f'data/carla/skip.json: bad entry {entry}')
    skip_paths = [e['path'].lower() for e in skip]
    credits = (root / 'licenses' / 'CARLA.txt').read_text(encoding='utf-8')
    for folder in carla_folders(root):
        if not re.search(re.escape(folder) + r'(?![\w])', credits):
            errors.append(f'{folder}: fetched by fetch-carla.ps1 but not named in licenses/CARLA.txt')
    # A single package is credited by its own name or its folder.
    for package in carla_files(root):
        folder, name = package.rsplit('/', 1)
        if not re.search(re.escape(name) + r'(?![\w])', credits) and not re.search(re.escape(folder) + r'(?![\w/])', credits):
            errors.append(f'{package}: fetched by fetch-carla.ps1 but neither it nor its folder is named in licenses/CARLA.txt')
        if any(package.lower() == s or package.lower().startswith(s.rstrip('*')) and s.endswith('*') for s in skip_paths):
            errors.append(f'{package}: fetched by fetch-carla.ps1 but on the CARLA skip list')
    fetched = root / 'Content' / 'Carla'
    if fetched.is_dir():
        for file in (f for f in fetched.rglob('*') if f.is_file()):
            rel = file.relative_to(fetched).as_posix().lower()
            name = rel.rsplit('/', 1)[-1]
            bare = rel.rsplit('.', 1)[0] if '.' in name else rel
            for s in skip_paths:
                if s.endswith('*'):
                    hit = rel.startswith(s[:-1])
                else:
                    hit = bare == s or rel == s or rel.startswith(s + '/')
                if hit:
                    errors.append(f'Content/Carla/{rel}: on the CARLA skip list but fetched (run scripts/fetch-carla.ps1)')
                    break
    props = root / 'data' / 'carla' / 'props.json'
    if props.is_file():
        for entry in load(props)['entries']:
            rel = entry['path'].replace('/Game/Carla/', '', 1).rsplit('.', 1)[0].lower()
            if any(rel.startswith(s[:-1]) if s.endswith('*') else rel == s or rel.startswith(s + '/') for s in skip_paths):
                errors.append(f'data/carla/props.json: {entry["key"]} is on the CARLA skip list')

    manifest_path = root / 'data' / 'assets' / 'cc0-manifest.json'
    if manifest_path.is_file():
        manifest = {(a['provider'], a['id']): a for a in load(manifest_path)['assets']}
        textures = load(root / 'data' / 'knowledge' / 'texture-manifest.json')
        extras = load(root / 'data' / 'assets' / 'cc0-extras.json')
        want = {('polyhaven', i) for i in textures.get('polyhaven', [])} | {('polyhaven', e['id']) for e in extras.get('polyhaven', [])}
        want |= {('ambientcg', i) for i in textures.get('ambientcg', [])} | {('ambientcg', e['id']) for e in extras.get('ambientcg', [])}
        for key in sorted(want - set(manifest)):
            errors.append(f'{key[0]}:{key[1]}: wanted but not in cc0-manifest.json (run scripts/fetch-cc0.ps1)')
        for key, asset in manifest.items():
            if asset.get('licence') != 'CC0-1.0':
                errors.append(f'{key[0]}:{key[1]}: licence is {asset.get("licence")}, not CC0-1.0')
            if not asset.get('files') or any(not f.get('sha256') for f in asset['files']):
                errors.append(f'{key[0]}:{key[1]}: files or SHA-256 missing')
        # Every CC0 id the material tables name must be one this repo fetches (a typo or a vanished id fails here, offline).
        for table in (root / 'data' / 'knowledge' / 'materials.json', root / 'lab' / 'surface-graph' / 'surface-rules.json'):
            if table.is_file():
                for provider, asset_id in sorted(set(re.findall(r'"(ambientcg|polyhaven):([A-Za-z0-9_]+)"', table.read_text(encoding='utf-8')))):
                    if (provider, asset_id) not in manifest:
                        errors.append(f'{table.name}: {provider}:{asset_id} is not in cc0-manifest.json')
        local = root / 'data' / 'art' / 'cc0'
        if local.is_dir():
            listed = {f'{k[0]}/{k[1]}/{f["name"]}' for k, a in manifest.items() for f in a['files']}
            for file in local.rglob('*'):
                rel = file.relative_to(local).as_posix()
                if file.is_file() and rel not in listed:
                    errors.append(f'data/art/cc0/{rel}: not in cc0-manifest.json')
    elif any(f.startswith('data/art/cc0/') for f in files):
        errors.append('data/art/cc0 is tracked but there is no cc0-manifest.json')
    return errors


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--root', default=str(Path(__file__).resolve().parent.parent))
    args = parser.parse_args()
    errors = check(Path(args.root))
    for error in errors:
        print('ASSET LICENCE:', error)
    print(f'asset licence check: {len(errors)} problems')
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
