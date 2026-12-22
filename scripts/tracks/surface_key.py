"""The key of a track's bundled racing surface, as OsdsTracks::SurfaceKey makes it (Source/OSDS/Private/World/OsdsTracks.cpp).

  python scripts/tracks/surface_key.py            says which rows of data/tracks/surfaces.json match tracks.json
  python scripts/tracks/surface_key.py --rekey <id>...    gives these rows the new key after a move of the start only

--rekey is right only when nothing but the start moved along the same straight: the start is in the key, but the
heights are fitted from the ground, the loop, the width and the banking (OsdsTracks::FitSurface), and the start only
says which straight is the front one. It refuses a track whose front and back banking differ: give that one a
"bank_at" (curate.py, BANK_AT) where the start was, and its key does not change at all.

A row whose key does not match is ignored by the game: run OSDS.Network.Tracks.BakeSurfaces after any change to a
banked track's width, banking, loop or start.
"""
import json, os, re, sys, zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def width(t):
    return min(max(t.get('width_m', 0.0), 6.0), 30.0) if t.get('width_m', 0.0) > 0 else 0.0


def key(t, version):
    at = t.get('bank_at', t['start'])
    text = (f"v{version}|{width(t):.3f}|{t['bank_turn_deg']:.2f}|{t['bank_front_deg']:.2f}|{t['bank_back_deg']:.2f}|{at[1]:.7f},{at[0]:.7f}"
            + ''.join(f'|{lon:.7f},{lat:.7f}' for lat, lon in t['loop'])
            + ''.join(f'|{d:.3f}' for d in t.get('bank_profile', {}).get('degrees', [])))
    return f"{zlib.crc32(text.encode('utf-32-le')):08x}"  # FCrc::StrCrc32: four bytes a character


def version():
    for folder, _, files in os.walk(os.path.join(ROOT, 'Source', 'OSDS')):
        for name in files:
            if name.startswith('OsdsTracks.'):
                found = re.search(r'SurfaceFitVersion\s*=\s*(\d+)', open(os.path.join(folder, name), encoding='utf-8').read())
                if found:
                    return int(found.group(1))
    raise SystemExit('SurfaceFitVersion not found')


def main():
    tracks = json.load(open(os.path.join(ROOT, 'data', 'tracks', 'tracks.json'), encoding='utf-8'))['tracks']
    path = os.path.join(ROOT, 'data', 'tracks', 'surfaces.json')
    text = open(path, encoding='utf-8', newline='').read()
    rows, v, bad = json.loads(text)['tracks'], version(), 0
    if sys.argv[1:2] == ['--rekey']:
        for t in tracks:
            if t['id'] in sys.argv[2:]:
                if t['bank_front_deg'] != t['bank_back_deg'] or 'bank_profile' in t:
                    raise SystemExit(f"{t['id']}: the start sets its banking; bake it again")
                old = rows[t['id']]['key']
                text = text.replace(f'"{t["id"]}": {{"key": "{old}"', f'"{t["id"]}": {{"key": "{key(t, v)}"')
        open(path, 'w', encoding='utf-8', newline='').write(text)
        rows = json.loads(text)['tracks']
    for t in tracks:
        if 'bank_turn_deg' in t:
            want, have = key(t, v), rows.get(t['id'], {}).get('key')
            bad += want != have
            print(f"{t['id']:16} {want} {'ok' if want == have else f'DIFFERS (bundled {have})'}")
    raise SystemExit(1 if bad else 0)


if __name__ == '__main__':
    main()
