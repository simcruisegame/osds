"""Draws the 36 track outlines into docs/index.html (between the tracks:start and tracks:end comments) from
data/tracks/tracks.json, so the website shows the same shapes the game races on. Run it after a track is added or changed:

    python scripts/site-tracks.py
"""
import html
import json
import math
import re

SHORT = re.compile(r' (International )?(Motor Speedway|Superspeedway|Speedway|Raceway|Motorsports Park|Sports Car Course|street circuit|International)\b.*$')


def outline(points, size=100.0, pad=7.0):
    lat0 = math.radians(sum(p[0] for p in points) / len(points))
    xy = [(p[1] * math.cos(lat0), -p[0]) for p in points]
    x0, x1 = min(p[0] for p in xy), max(p[0] for p in xy)
    y0, y1 = min(p[1] for p in xy), max(p[1] for p in xy)
    k = (size - 2 * pad) / max(x1 - x0, y1 - y0)
    ox, oy = (size - k * (x1 - x0)) / 2, (size - k * (y1 - y0)) / 2
    return 'M' + 'L'.join(f'{ox + k * (x - x0):.1f} {oy + k * (y - y0):.1f}' for x, y in xy) + 'Z'


def main():
    tracks = json.load(open('data/tracks/tracks.json', encoding='utf-8'))['tracks']
    items = []
    for t in tracks:
        name = t['name'].replace('Motor Speedway road course', 'road course') if t['id'] == 'indianapolisrc' else t['name']
        short = name if t['id'] in ('indianapolisrc', 'charlotteroval', 'roadamerica') else SHORT.sub('', name)
        short = {'charlotteroval': 'Charlotte Roval', 'cota': 'Circuit of the Americas'}.get(t['id'], short)
        # (nor has a road course laid inside an oval: its loop is the oval's).
        shape = t.get('course') or (t.get('loop') if t['kind'] == 'oval' else None)
        # A street circuit runs on public streets and has no outline in the file: its street's sign stands for it.
        art = f'<path d="{outline(shape)}"/>' if shape else (
            '<rect x="3" y="36" width="94" height="28" rx="4" fill="#1f7a57" stroke="#fff" stroke-width="2"/>'
            f'<text x="50" y="54" text-anchor="middle" font-family="Overpass,sans-serif" font-weight="700" font-size="11.5" fill="#fff">{html.escape(t.get("street") or "Road course")}</text>')
        items.append(f'<li><svg viewBox="0 0 100 100" aria-hidden="true">{art}</svg>'
                     f'<b>{html.escape(short)}</b><span>{t["length_mi"]:g} mi</span></li>')
    page = open('docs/index.html', encoding='utf-8', newline='').read()
    nl = '\r\n' if '\r\n' in page else '\n'
    new, n = re.subn(r'(<!-- tracks:start -->).*?(<!-- tracks:end -->)', lambda m: m[1] + nl + nl.join(items) + nl + m[2], page, flags=re.S)
    assert n == 1, 'docs/index.html has no tracks:start / tracks:end comments'
    open('docs/index.html', 'w', encoding='utf-8', newline='').write(new)
    print(f'{len(items)} tracks drawn')


if __name__ == '__main__':
    main()
