"""Asks each ground photograph source (data/imagery/sources.json) for one map tile and prints what came: pixels, size,
time and centimetres a pixel. It uses the network, so a person starts it; no check runs it.

  python -I scripts/probe-imagery.py --list                 the plan only, no network
  python -I scripts/probe-imagery.py                        every source in use, one tile each
  python -I scripts/probe-imagery.py --only in_current      one source (more: a,b,c)
  python -I scripts/probe-imagery.py --keep DIR             keep the pictures, to look at them

The large files (cog_index, zip_index) go through the map helper: --helper "bun helper/atlas.mjs" (the default) or tools/atlas.exe.
One request at a time, a second between sources, and a host that says "slow down" is not asked again.
"""
import argparse
import json
import math
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
AGENT = 'OSDS-probe (open-source driving simulator)'
HALF = 20037508.342789244
SIDE = 2 * HALF / 65536


def tile_of(lon, lat):
    return int((lon + 180) / 360 * 65536), int((1 - math.asinh(math.tan(math.radians(lat))) / math.pi) / 2 * 65536)


def ground_m(y):
    return SIDE / math.cosh(math.pi * (1 - 2 * (y + 0.5) / 65536))


def picture_size(s, y):
    """As OsdsStatePhotos::PictureSize."""
    size = 4096 if ground_m(y) * 100 / max(s['cm'], s.get('usedCm', 0)) > 2048 * 1.15 else 2048
    if s['access'] in ('arcgis_tiles', 'xyz'):
        size = min(size, 256 << max(0, min(4, s.get('maxZoom', 19) - 16)))
    return size


def plan(s, x, y, size):
    """As OsdsStatePhotos::Plan: the addresses, and the pixels each must give."""
    if s['access'] == 'arcgis_export':
        piece, most = size, min(*s.get('maxPicture', [4096, 4096]), s.get('piece', size))
        while piece > most and piece > 256:
            piece //= 2
    elif s['access'] in ('arcgis_tiles', 'xyz'):
        piece = 256
    else:
        return [], 0
    n, west, north = size // piece, x * SIDE - HALF, HALF - y * SIDE
    step, out = SIDE / n, []
    for j in range(n):
        for i in range(n):
            v = {'xmin': '%.3f' % (west + i * step), 'ymin': '%.3f' % (north - (j + 1) * step), 'xmax': '%.3f' % (west + (i + 1) * step),
                 'ymax': '%.3f' % (north - j * step), 'w': str(piece), 'h': str(piece), 'z': str(16 + int(math.log2(n))), 'x': str(x * n + i), 'y': str(y * n + j)}
            url = s['endpoint']
            for key, value in v.items():
                url = url.replace('{%s}' % key, value)
            out.append(url)
    return out, piece


def picture_pixels(b):
    """Width and height from a JPEG's or a PNG's head; None for anything else."""
    if b[:8] == b'\x89PNG\r\n\x1a\n':
        return struct.unpack('>II', b[16:24])
    if b[:2] != b'\xff\xd8':
        return None
    at = 2
    while at + 9 < len(b) and b[at] == 0xFF:
        if 0xC0 <= b[at + 1] <= 0xCF and b[at + 1] not in (0xC4, 0xC8, 0xCC):
            h, w = struct.unpack('>HH', b[at + 5:at + 9])
            return w, h
        at += 2 + struct.unpack('>H', b[at + 2:at + 4])[0]
    return None


def probe_live(s, x, y, size, keep):
    urls, piece = plan(s, x, y, size)
    total, longest, started = 0, 0.0, time.time()
    for k, url in enumerate(urls):
        t = time.time()
        with urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': AGENT}), timeout=s.get('timeout', 40) + 20) as r:
            body = r.read()
            if s['access'] != 'arcgis_export' and r.geturl() != url:
                return 'part %d: sent elsewhere (no photograph there)' % (k + 1)
        longest, total = max(longest, time.time() - t), total + len(body)
        if picture_pixels(body) != (piece, piece):
            return 'part %d of %d is no %d px picture: %r' % (k + 1, len(urls), piece, body[:120])
        if keep:
            (keep / ('%s-%d.%s' % (s['id'], k, 'png' if body[0] == 0x89 else 'jpg'))).write_bytes(body)
    return 'ok, %.2f MB in %.1f s (%d requests, the slowest %.1f s)%s' % (total / 1048576, time.time() - started, len(urls), longest,
                                                                         ', very small: look for an empty picture' if total < size * size / 60 else '')


def probe_file(s, x, y, size, keep, helper):
    cache = Path(tempfile.mkdtemp(prefix='osds-probe-'))
    try:
        t = time.time()
        r = subprocess.run([*helper, 'photo', str(cache), str(x), str(y), str(size), s['id'], str(ROOT / 'data/imagery/sources.json')],
                           cwd=ROOT, capture_output=True, text=True, encoding='utf-8', timeout=400)
        if r.returncode:
            return 'failed: ' + r.stderr.strip()[-200:]
        j = json.loads(r.stdout.strip().splitlines()[-1])
        if 'none' in j:
            return 'no picture: ' + j['none']
        if keep:
            (keep / (s['id'] + '.ppm')).write_bytes(b'P6 %d %d 255\n' % (size, size) + (cache / j['photo']).read_bytes())
        return 'ok, %.2f MB read out of the file in %.1f s (%d requests)' % (j['bytes'] / 1048576, time.time() - t, j['requests'])
    finally:
        shutil.rmtree(cache, ignore_errors=True)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--list', action='store_true')
    p.add_argument('--only', default='')
    p.add_argument('--keep', type=Path)
    p.add_argument('--helper', default='bun helper/atlas.mjs')
    a = p.parse_args(argv)
    sources = json.loads((ROOT / 'data/imagery/sources.json').read_text(encoding='utf-8'))['sources']
    only = [i for i in a.only.split(',') if i]
    if set(only) - {s['id'] for s in sources}:
        p.error('unknown source: ' + ', '.join(sorted(set(only) - {s['id'] for s in sources})))
    if a.keep:
        a.keep.mkdir(parents=True, exist_ok=True)
    helper, resting, bad = shlex.split(a.helper), set(), 0
    helper[0] = shutil.which(helper[0]) or helper[0]
    for s in sources:
        if s['id'] not in only if only else 'off' in s:
            continue
        x, y = tile_of(*s['test'])
        size = picture_size(s, y)
        head = '%-30s tile %d/%d  %d px, %.1f cm a pixel (source %g cm)' % (s['id'], x, y, size, ground_m(y) * 100 / size, s['cm'])
        if a.list:
            print(head, ' %d request(s)' % len(plan(s, x, y, size)[0]) if not s['access'].endswith('_index') else ' through the helper', flush=True)
            continue
        host = urllib.parse.urlsplit(s['endpoint']).hostname or s['id']
        if host in resting:
            print(head, ' not asked: the host said to wait', flush=True)
            continue
        try:
            said = probe_file(s, x, y, size, a.keep, helper) if s['access'].endswith('_index') else probe_live(s, x, y, size, a.keep)
        except urllib.error.HTTPError as e:
            said = 'failed: HTTP %d' % e.code
            if e.code in (403, 429, 503):
                resting.add(host)
        except Exception as e:  # noqa: BLE001 - one source must not stop the rest
            said = 'failed: %s' % e
        bad += not said.startswith('ok')
        print(head, ' ' + said, flush=True)
        time.sleep(1)
    if not a.list:
        print('%d without a picture' % bad)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
