"""Prove that every model the game may place is a file, and what the 4.4 rows add. No network, no Unreal.

    python scripts/check-assets.py            the catalogue rows, their named maps and the traffic-signal parts
    python scripts/check-assets.py --size     also what data/knowledge/assets/more.json adds to the cook, in MB of source files

The cook takes the same rows: OsdsBuildWorldMaterialsCommandlet writes DA_OsdsCarlaCookList from OsdsCarlaCatalog::Entries()
(props.json, carla.json, more.json, world-props.json) and the signal parts; models under data/ are packaged with data/. An entry whose file is
missing is dropped by the catalogue without a word, so this check is where it shows.
"""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LISTS = ('data/carla/props.json', 'data/knowledge/assets/carla.json', 'data/knowledge/assets/more.json',
         'data/knowledge/assets/world-props.json')
MORE, PROPS = LISTS[2:]


def rows(name):
    return json.loads((ROOT / name).read_text(encoding='utf-8'))['entries']


def asset_file(path):
    """/Game/A/B.B -> Content/A/B.uasset; data/x.glb -> itself."""
    if path.startswith('/Game/'):
        return ROOT / 'Content' / (path[len('/Game/'):].split('.')[0] + '.uasset')
    return ROOT / path


def signal_parts():
    text = (ROOT / 'Source/OSDS/Private/World/OsdsSignals.cpp').read_text(encoding='utf-8')
    return sorted(set(re.findall(r'"(/Game/Carla/[^"]+\.[^"]+)"', text)))


def closure(paths):
    """A model's file with every /Game asset it names, and theirs (package names stand as text in a .uasset)."""
    seen, todo = {}, [asset_file(p) for p in paths]
    while todo:
        f = todo.pop()
        if f in seen or not f.exists():
            continue
        seen[f] = f.stat().st_size
        if f.suffix != '.uasset':
            continue
        for name in re.findall(rb'/Game/Carla/[A-Za-z0-9_/\-]+', f.read_bytes()):
            todo.append(ROOT / 'Content' / (name.decode()[len('/Game/'):] + '.uasset'))
    return seen


def problems():
    bad, checked = [], 0
    art = (ROOT / 'Content/Carla').exists()
    for name in LISTS:
        for e in rows(name):
            for p in [e['path']] + e.get('textures', []) + [l['path'] for l in e.get('lods', [])]:
                if p.startswith('/Game/') and not art:
                    continue
                checked += 1
                if not asset_file(p).is_file():
                    bad.append(f'{name}: {e["key"]}: no file for {p}')
    for p in signal_parts() if art else []:
        checked += 1
        if not asset_file(p).is_file():
            bad.append(f'OsdsSignals.cpp: no file for {p}')
    return bad, checked, art


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--size', action='store_true')
    args = ap.parse_args()
    bad, checked, art = problems()
    for b in bad:
        print('MISSING', b)
    print(f'{checked} files checked, {len(bad)} missing' + ('' if art else ' (Content/Carla is not fetched: only the models under data/)'))
    if args.size and art:
        before = [e['path'] for n in LISTS[:2] for e in rows(n)] + [t for n in LISTS[:2] for e in rows(n) for t in e.get('textures', [])] + signal_parts()
        old = closure(before)
        new = {f: s for f, s in closure([e['path'] for e in rows(MORE)] + [t for e in rows(MORE) for t in e.get('textures', [])]).items() if f not in old}
        for f, s in sorted(new.items(), key=lambda kv: -kv[1]):
            print(f'{s / 1e6:8.2f} MB  {f.relative_to(ROOT).as_posix()}')
        print(f'more.json adds {len(new)} files, {sum(new.values()) / 1e6:.0f} MB of source files (cooked size not measured)')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
