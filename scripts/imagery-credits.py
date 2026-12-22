"""The credits of the ground photographs, out of data/imagery/sources.json, and a check that nothing is missing.

  python -I scripts/imagery-credits.py           write the table into data/LICENSES.md (after a row was added or changed)
  python -I scripts/imagery-credits.py --check   change nothing; fail when a row or its credit is wrong (scripts/check.ps1)

The game's own credits page is made from the same file when the game runs (OsdsStatePhotos::Credits). No network.
"""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LIST = 'data/imagery/sources.json'
PAGE = 'data/LICENSES.md'
START, END = '<!-- ground photographs: start (scripts/imagery-credits.py) -->', '<!-- ground photographs: end -->'
KINDS = {'arcgis_export': ['{xmin}', '{ymin}', '{xmax}', '{ymax}', '{w}', '{h}'], 'arcgis_tiles': ['{z}', '{x}', '{y}'],
         'xyz': ['{z}', '{x}', '{y}'], 'cog_index': [], 'zip_index': []}
NEED = {'id': str, 'place': str, 'area': list, 'test': list, 'access': str, 'endpoint': str, 'cm': (int, float), 'years': str,
        'year': int, 'credit': str, 'licence': str, 'licenceUrl': str, 'order': int}


def faults(sources):
    """What is wrong with the rows, in words."""
    out, seen = [], set()
    for i, s in enumerate(sources):
        name = s.get('id', 'row %d' % i)
        for key, kind in NEED.items():
            if not isinstance(s.get(key), kind) or s.get(key) in ('', []):
                out.append('%s: %s is missing or wrong' % (name, key))
        if any(o.startswith(name + ':') for o in out):
            continue
        if name in seen:
            out.append(name + ': twice')
        seen.add(name)
        if not re.fullmatch(r'[a-z0-9_]+', name):
            out.append(name + ': an id is small letters, numbers and _ (it is part of file names)')
        if s['access'] not in KINDS:
            out.append('%s: unknown access %s' % (name, s['access']))
            continue
        for part in KINDS[s['access']]:
            if part not in s['endpoint']:
                out.append('%s: no %s in the endpoint' % (name, part))
        w, south, e, n = s['area']
        lon, lat = s['test']
        if not (-180 <= w < lon < e <= 180 and -90 < south < lat < n < 90):
            out.append(name + ': the test place is not inside the area')
        if not (s['endpoint'].startswith('https://') or s['access'].endswith('_index') and s['endpoint'].startswith('{')):
            out.append(name + ': the endpoint is not https')
        if not s['licenceUrl'].startswith('https://'):
            out.append(name + ': the licence link is not https')
        if re.match(r'https://(www\.)?creativecommons\.org/', s['licenceUrl']) or re.search(r'/search\?|\?limit=', s['licenceUrl']):
            out.append(name + ': the licence link must be the page where the maker gives the licence for these photographs, not a general one or a search')
        if 'off' in s and (not isinstance(s['off'], str) or len(s['off']) < 20):
            out.append(name + ': off needs the reason in words')
        if s['access'].endswith('_index') and 'off' not in s and not (s.get('proj4') and s.get('index', {}).get('kind') in ('grid', 'stac', 'arcgis')):
            out.append(name + ': no projection or no list of files')
        if s['licence'].startswith('CC BY') and 'changed by OSDS' not in s['credit'].replace('Changed', 'changed') and 'off' not in s:
            out.append(name + ': CC BY asks to say that we change the pictures')
    return out


def table(sources):
    cell = lambda t: t.replace('|', '/')
    rows = ['| Place | Years, pixel | Credit | Licence |', '|---|---|---|---|']
    for s in sources:
        state = ' **Not used:** ' + cell(s['off']) if 'off' in s else ''
        rows.append('| %s (`%s`)%s | %s, %g cm | %s | [%s](%s) |' % (cell(s['place']), s['id'], state, s['years'], s['cm'], cell(s['credit']), cell(s['licence']), s['licenceUrl']))
    notices = []
    for s in sources:
        if s.get('notice') and s['notice'] not in [n for _, n in notices]:
            notices.append((s['id'], s['notice']))
    text = '\n'.join(rows) + '\n\nNotices that go with every copy (the game also writes them beside the pictures it keeps):\n'
    return text + ''.join('\n> **`%s`**: %s\n' % pair for pair in notices)


def page_with(text, sources):
    if text.count(START) != 1 or text.count(END) != 1:
        raise ValueError(PAGE + ': the marks for the table are missing')
    before, rest = text.split(START)
    return before + START + '\n' + table(sources) + END + rest.split(END)[1]


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--check', action='store_true')
    p.add_argument('--root', type=Path, default=ROOT)
    a = p.parse_args(argv)
    sources = json.loads((a.root / LIST).read_text(encoding='utf-8'))['sources']
    out = faults(sources)
    page = a.root / PAGE
    now = page.read_text(encoding='utf-8')
    if not out:
        want = page_with(now, sources)
        if a.check and want != now:
            out.append(PAGE + ' is not up to date: run python -I scripts/imagery-credits.py')
        elif want != now:
            page.write_text(want, encoding='utf-8', newline='\n')
    for line in out:
        print(line)
    print('ground photographs: %d sources (%d not used yet), %d faults' % (len(sources), sum('off' in s for s in sources), len(out)))
    return 1 if out else 0


if __name__ == '__main__':
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8')
    sys.exit(main())
