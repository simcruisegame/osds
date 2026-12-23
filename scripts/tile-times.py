"""Where the time of each map tile went: a table of the OSDS TILE lines in a game log (OsdsTileTimes.h).

Usage: python -I scripts/tile-times.py <game.log> [more logs] [--tiles] [--csv <file>] [--limit 5]

Each part is how long the tile waited for it, in ms; the parts follow each other, so they add up to the total. The time in
none of them is `other`. The script ends with 1 when `other` is over the limit (5 % of the total) for any tile, or when the
build's own parts are that far from `build`; with 2 when a log has no tile lines or cannot be read. Tiles that left before they were finished,
failed tiles and tiles still loading when the log ends have no line.
--tiles also shows the map numbers. They say where the drive was: leave them out of anything others will read.
"""
import argparse
import csv
import datetime
import os
import re
import statistics
import sys

PARTS = ['queue', 'helper', 'parse', 'facts', 'photowait', 'build', 'a14', 'a16', 'sharp', 'history', 'wear', 'inbox', 'install', 'collision', 'pictures']
BUILD = ['mask', 'roads', 'terrain', 'ribbons', 'buildings', 'markings', 'web', 'draw', 'grass', 'tops']
FLAGS = ['photo', 'first', 'saved', 'late']
ROUNDING_MS = 10  # every number in the line is rounded to a whole ms

TILE = re.compile(r'OSDS TILE v1 (\S+) (.*)')
PAIR = re.compile(r'(\w+)=(-?[\d.]+)')
STAMP = re.compile(r'^\[(\d{4})\.(\d\d)\.(\d\d)-(\d\d)\.(\d\d)\.(\d\d):(\d{3})\]')
SEAM = re.compile(r'Tile \S+ seams with \S+: (\d+) roads meet, worst step ([\d.]+) cm .*?along it, worst ([\d.]+) cm')
SIDE = re.compile(r'sideways: middles up to ([\d.]+) cm apart, paved edges up to ([\d.]+) cm')


def stamp(line):
    m = STAMP.match(line)
    if not m:
        return None
    year, month, day, hour, minute, second, ms = map(int, m.groups())
    return datetime.datetime(year, month, day, hour, minute, second, ms * 1000)


def read(path):
    with open(path, 'rb') as f:
        raw = f.read()
    return raw.decode('utf-16' if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else 'utf-8-sig', 'replace').splitlines()


def parse(lines):
    """The tiles, the edges, and for each drive the seconds until its ninth finished tile."""
    tiles, seams, ninth = [], [], []
    asked, count = None, 0
    for line in lines:
        m = TILE.search(line)
        if m:
            row = {k: float(v) for k, v in PAIR.findall(m.group(2))}
            row['tile'] = m.group(1)
            tiles.append(row)
            count += 1
            at = stamp(line)
            if count == 9 and asked and at:
                ninth.append((at - asked).total_seconds())
            continue
        if 'LogOsdsWorld' in line and ': Drive at ' in line:
            asked, count = stamp(line), 0
            continue
        m = SEAM.search(line)
        if m:
            side = SIDE.search(line)
            seams.append({'roads': int(m.group(1)), 'height': max(float(m.group(2)), float(m.group(3))),
                          'middle': float(side.group(1)) if side else None, 'edge': float(side.group(2)) if side else None})
    return tiles, seams, ninth


def faults(tiles, limit=5.0):
    """What does not add up. `other` is worked out here again from the parts, not taken from the line."""
    out = []
    for i, t in enumerate(tiles, 1):
        missing = [k for k in ['total'] + PARTS + BUILD if k not in t]
        if missing:
            out.append(f'tile {i}: no {", ".join(missing)} in its line')
            continue
        other = t['total'] - sum(t[k] for k in PARTS)
        if abs(other) > max(limit / 100 * t['total'], ROUNDING_MS):
            out.append(f'tile {i}: {other:.0f} ms of {t["total"]:.0f} are in no part')
        rest = t['build'] - sum(t[k] for k in BUILD)
        if abs(rest) > max(limit / 100 * t['build'], ROUNDING_MS):
            out.append(f'tile {i}: {rest:.0f} ms of the build\'s {t["build"]:.0f} are in none of its parts')
    return out


def table(tiles, columns, names=None):
    def cells(label, values):
        return [label] + [f'{v:.1f}' if c == 'worst' else f'{v:.0f}' for c, v in zip(columns, values)]
    rows = [['tile'] + columns]
    for i, t in enumerate(tiles, 1):
        rows.append(cells(t['tile'] if names else str(i), [t.get(c, 0.0) for c in columns]))
    for label, of in (('mean', statistics.fmean), ('median', statistics.median), ('worst', max)):
        rows.append(cells(label, [of([t.get(c, 0.0) for t in tiles]) for c in columns]))
    widths = [max(len(r[k]) for r in rows) for k in range(len(rows[0]))]
    return '\n'.join('  '.join(c.rjust(w) for c, w in zip(r, widths)) for r in rows)


def report(path, tiles, seams, ninth, names, limit):
    # The file's name only: its folder may hold a user name.
    out = [f'{os.path.basename(path)}: {len(tiles)} tiles, times in ms']
    if tiles:
        out += [table(tiles, ['total'] + PARTS + ['other'], names), '', 'The build, and the work of the install on the game thread (worst: its longest step):',
                table(tiles, ['build'] + BUILD + ['work', 'worst', 'tris'], names), '']
        out.append(', '.join(f'{k} {sum(1 for t in tiles if t.get(k))}' for k in FLAGS) + f' (of {len(tiles)}; first: a photograph was not on this PC yet)')
    for seconds in ninth:
        out.append(f'ninth tile finished {seconds:.1f} s after the drive was asked for')
    if seams:
        text = f'{len(seams)} edges, {sum(1 for s in seams if s["height"] > 2.0)} over 2 cm in height, worst {max(s["height"] for s in seams):.1f} cm'
        sides = [s for s in seams if s['edge'] is not None and s['roads'] > 0]
        if sides:
            text += (f'; sideways, {len(sides)} edges with roads that meet: {sum(1 for s in sides if s["edge"] > 2.0)} over 2 cm,'
                     f' middles up to {max(s["middle"] for s in sides):.1f} cm, paved edges up to {max(s["edge"] for s in sides):.1f} cm')
        out.append(text)
    wrong = faults(tiles, limit)
    out += ['DOES NOT ADD UP: ' + w for w in wrong]
    if tiles and not wrong:
        out.append(f'every tile adds up within {limit:g} %')
    return '\n'.join(out), bool(wrong)


def main(argv):
    ask = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ask.add_argument('logs', nargs='+')
    ask.add_argument('--tiles', action='store_true', help='show the map numbers (they say where the drive was)')
    ask.add_argument('--csv', help='write every tile to this file too')
    ask.add_argument('--limit', type=float, default=5.0, help='percent of the total that may be in no part')
    args = ask.parse_args(argv)
    code, rows = 0, []
    for number, path in enumerate(args.logs, 1):
        try:
            lines = read(path)
        except OSError as e:
            print(f'{os.path.basename(path)}: cannot be read ({e.strerror})\n')
            code = 2
            continue
        tiles, seams, ninth = parse(lines)
        text, wrong = report(path, tiles, seams, ninth, args.tiles, args.limit)
        print(text + '\n')
        code = max(code, 2 if not tiles else 1 if wrong else 0)
        rows += [dict(t, log=number, tile=t['tile'] if args.tiles else i) for i, t in enumerate(tiles, 1)]
    if args.csv:
        with open(args.csv, 'w', encoding='utf-8', newline='') as f:
            out = csv.DictWriter(f, ['log', 'tile', 'total'] + PARTS + ['other'] + BUILD + ['work', 'worst', 'tris'] + FLAGS, restval='', extrasaction='ignore')
            out.writeheader()
            out.writerows(rows)
    return code


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
