"""Draws a track card from above as a PNG, to check it by eye.

  uv run --no-project --with pillow python scripts/tracks/draw.py <out dir> [--layout] <id>...

--layout draws only the course (every raceway line in grey under it), with the start, the direction and the length.
"""
import json, math, os, sys
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SIZE, MARGIN, KEY_W, SS = 1500, 40, 330, 2
# fact: fill or line colour, width in px, in drawing order (grounds first)
STYLE = [('track_area', '#c9c4d6', 1), ('grass', '#cfe6b8', 1), ('woods', '#8fbf7f', 2), ('water', '#8cc4ea', 3), ('camping', '#f3d9a4', 2), ('parking', '#d5d5dd', 1),
         ('paved_runoff', '#a9a9b8', 1), ('gravel', '#e0b060', 2), ('pit_stalls', '#7f9fbf', 1), ('kerbs', '#ff5050', 1), ('paddock_roads', '#b9b2a6', 2), ('buildings', '#8a5a44', 1), ('grandstands', '#d62728', 2),
         ('layouts', '#8d8d8d', 4), ('pit_lane', '#1f77b4', 4), ('fences', '#9467bd', 1), ('barriers', '#111111', 2), ('bridges', '#ff7f0e', 5),
         ('tunnels', '#e377c2', 5), ('street_lamps', '#f2e08a', 1), ('light_towers', '#f2c400', 4)]


def font(px):
    for name in ('arial.ttf', 'DejaVuSans.ttf'):
        try:
            return ImageFont.truetype(name, px)
        except OSError:
            pass
    return ImageFont.load_default()


def draw(card, track, layout):
    course = card['course'] or [track['start']]
    pts = list(course)
    if not layout or not card['course']:
        pts += [p for k in ('buildings', 'grandstands', 'parking') for f in card['features'].get(k, []) for p in f['g']]
    else:
        pts += [p for f in card['features'].get('pit_lane', []) for p in f['g']]
    s, n = min(p[0] for p in pts), max(p[0] for p in pts)
    w, e = min(p[1] for p in pts), max(p[1] for p in pts)
    k = math.cos(math.radians((s + n) / 2))
    scale = (SIZE - 2 * MARGIN) / max((e - w) * k, n - s) * SS
    W, H = int((e - w) * k * scale) + (2 * MARGIN + KEY_W) * SS, max(int((n - s) * scale) + 2 * MARGIN * SS, 900 * SS)
    im = Image.new('RGB', (W, H), 'white')
    d = ImageDraw.Draw(im)
    at = lambda p: ((p[1] - w) * k * scale + MARGIN * SS, (n - p[0]) * scale + MARGIN * SS)
    for kind, colour, width in STYLE:
        if layout and kind not in ('layouts', 'pit_lane'):
            continue
        items = sorted(card['features'].get(kind, []), key=lambda f: -len(f['g']) if f['shape'] == 'area' else 0)
        for f in items:
            g = [at(p) for p in f['g']]
            if f['shape'] == 'area' and kind not in ('barriers', 'fences', 'layouts', 'pit_lane'):
                d.polygon(g, fill=colour)
            elif f['shape'] == 'point':
                r = (width + 1) * SS
                d.ellipse((g[0][0] - r, g[0][1] - r, g[0][0] + r, g[0][1] + r), fill=colour)
            else:
                d.line(g, fill=colour, width=width * SS, joint='curve')
    if card['course']:
        g = [at(p) for p in card['course'] + card['course'][:1]]
        d.line(g, fill='#0b3d91' if layout else '#000000', width=(6 if layout else 5) * SS, joint='curve')
        x, y = at(track['start'])
        b = math.radians(track['bearing'])
        ux, uy = math.sin(b), -math.cos(b)
        d.line((x - uy * 16 * SS, y + ux * 16 * SS, x + uy * 16 * SS, y - ux * 16 * SS), fill='#00a000', width=5 * SS)
        tip = (x + ux * 60 * SS, y + uy * 60 * SS)
        d.line((x, y, *tip), fill='#00a000', width=4 * SS)
        d.polygon([(tip[0] + ux * 14 * SS, tip[1] + uy * 14 * SS), (tip[0] - uy * 9 * SS, tip[1] + ux * 9 * SS), (tip[0] + uy * 9 * SS, tip[1] - ux * 9 * SS)], fill='#00a000')
    x, y = W - KEY_W * SS + 10 * SS, MARGIN * SS
    d.rectangle((x - 20 * SS, 0, W, H), fill='white')
    def say(text, px=15, fill='black'):
        nonlocal y
        d.text((x, y), text, font=font(px * SS), fill=fill)
        y += int(px * 1.45) * SS
    say(card['id'], 24)
    if card['course']:
        say(f"map {track['mapped_mi']:.3f} mi, published {track['length_mi']:g} mi")
    say('green: start line and direction', 13)
    for kind, colour, _ in STYLE:
        if layout and kind not in ('layouts', 'pit_lane') or kind not in card['features']:
            continue
        d.rectangle((x, y + 3 * SS, x + 18 * SS, y + 17 * SS), fill=colour)
        d.text((x + 26 * SS, y), f"{kind.replace('_', ' ')} ({card['facts'][kind].get('count', 0)})", font=font(14 * SS), fill='black')
        y += 22 * SS
    bar = 200.0 / 110540 * scale
    y += 14 * SS
    d.line((x, y, x + bar, y), fill='black', width=3 * SS)
    y += 6 * SS
    say('200 m, north is up', 13)
    say('© OpenStreetMap contributors, ODbL', 13)
    return im.resize((W // SS, H // SS), Image.LANCZOS)


def main():
    args = [a for a in sys.argv[1:] if a != '--layout']
    layout = '--layout' in sys.argv
    tracks = {t['id']: t for t in json.load(open(os.path.join(ROOT, 'data', 'tracks', 'tracks.json'), encoding='utf-8'))['tracks']}
    os.makedirs(args[0], exist_ok=True)
    for tid in args[1:]:
        card = json.load(open(os.path.join(ROOT, 'data', 'tracks', 'cards', tid + '.json'), encoding='utf-8'))
        path = os.path.join(args[0], f"{tid}-{'layout' if layout else 'card'}.png")
        draw(card, tracks[tid], layout).save(path)
        print(path)


if __name__ == '__main__':
    main()
