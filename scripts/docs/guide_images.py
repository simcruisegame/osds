# Draws the pictures of the short docs pages into docs/images/guide/:
#   python scripts/docs/guide_images.py
# The car chart, the track outlines and the surface colours are read from data/; run it again when
# those files change. Needs only Python. Colours: docs/brand/README.md.
import json, math, os, re
from html import escape

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'docs', 'images', 'guide')
BG, PANEL, LINE = '#1B2128', '#28313A', '#46535F'
INK, SOFT, AMBER, VERGE = '#F4EFE4', '#C6CDD3', '#F5B53F', '#1F7A57'
LEAF, ICE, KERB, CORAL, ROAD = '#5FC79B', '#8CC1F2', '#5B6672', '#E98B7D', '#3A434C'
W = 840


def T(x, y, s, size=16, fill=INK, a='start', b=False):
    return (f'<text x="{x:g}" y="{y:g}" font-size="{size:g}" fill="{fill}"'
            + (f' text-anchor="{a}"' if a != 'start' else '') + (' font-weight="700"' if b else '') + f'>{escape(s)}</text>')


def TT(x, y, lines, size=16, fill=SOFT, a='start', gap=1.35):
    return ''.join(T(x, y + i * size * gap, s, size, fill, a) for i, s in enumerate(lines))


def R(x, y, w, h, fill=PANEL, stroke=None, rx=10, sw=1.5):
    return (f'<rect x="{x:g}" y="{y:g}" width="{w:g}" height="{h:g}" rx="{rx:g}" fill="{fill}"'
            + (f' stroke="{stroke}" stroke-width="{sw:g}"' if stroke else '') + '/>')


def C(x, y, r, fill=PANEL, stroke=None, sw=2):
    return f'<circle cx="{x:g}" cy="{y:g}" r="{r:g}" fill="{fill}"' + (f' stroke="{stroke}" stroke-width="{sw:g}"' if stroke else '') + '/>'


def P(d, stroke=AMBER, sw=3, fill='none', dash=None):
    return (f'<path d="{d}" fill="{fill}" stroke="{stroke}" stroke-width="{sw:g}" stroke-linecap="round" stroke-linejoin="round"'
            + (f' stroke-dasharray="{dash}"' if dash else '') + '/>')


def arrow(x1, y1, x2, y2, col=AMBER, sw=3):
    t = math.atan2(y2 - y1, x2 - x1)
    h = ''.join(f'M{x2:g} {y2:g}L{x2 - 11 * math.cos(t + s):.1f} {y2 - 11 * math.sin(t + s):.1f}' for s in (.5, -.5))
    return P(f'M{x1:g} {y1:g}L{x2:g} {y2:g}{h}', col, sw)


def num(x, y, n):
    return C(x, y, 17, AMBER) + T(x, y + 6.5, str(n), 18, BG, 'middle', True)


def at(x, y, body, s=1, rot=0):
    return f'<g transform="translate({x:g} {y:g})' + (f' rotate({rot:g})' if rot else '') + (f' scale({s:g})' if s != 1 else '') + f'">{body}</g>'


def car(col=AMBER):
    """A plain car from above, 64 long, nose to the right, centred."""
    return R(-32, -14, 64, 28, col, rx=9) + P('M12-10Q18 0 12 10L4 8V-8Z', BG, 0, BG) + P('M-22-9L-16-7V7L-22 9Z', BG, 0, BG)


def side(col=AMBER, glass=BG):
    """A plain car from the side, 120 long, nose to the right, wheels on y=0."""
    return (P('M-58-12Q-60-26-46-29L-28-31Q-14-48 4-48Q22-48 34-31L50-27Q60-24 59-12Z', col, 0, col)
            + P('M-20-31Q-9-42 2-42V-31ZM7-42Q18-42 26-31H7Z', glass, 0, glass)
            + ''.join(C(x, -11, 11, '#0E1216', SOFT, 3) for x in (-35, 36)))


def tree(x, y, s=1):
    return at(x, y, P('M0 0V-14', '#95BFA8', 3) + P('M0-42L-13-10H13Z', LEAF, 0, LEAF), s)


def wheel(s=1):
    return at(0, 0, C(0, 0, 32, 'none', AMBER, 7) + C(0, 0, 8, AMBER) + P('M-29 0H29M0 5V29', AMBER, 6), s)


def window(body):
    return R(-44, -30, 88, 60, BG, AMBER, 6, 3) + P('M-44-15H44', AMBER, 3) + body


def save(name, h, title, body):
    text = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{h}" viewBox="0 0 {W} {h}" role="img" aria-labelledby="t" '
            f'font-family="Overpass, \'Segoe UI\', Arial, Helvetica, sans-serif">\n<title id="t">{escape(title)}</title>\n'
            + R(0, 0, W, h, BG, rx=16) + '\n' + T(28, 46, title, 26, INK, b=True) + '\n' + body.replace('><', '>\n<') + '\n</svg>\n')
    with open(os.path.join(OUT, name + '.svg'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)


def load(*p):
    with open(os.path.join(ROOT, 'data', *p), encoding='utf-8') as f:
        return json.load(f)


def steps(name, title, items, h=290):
    """Numbered cards with a picture each: (heading, lines, picture centred on 0,0)."""
    n = len(items)
    w = (W - 56 - (n - 1) * 26) / n
    b = ''
    for i, (head, lines, pic) in enumerate(items):
        x = 28 + i * (w + 26)
        b += R(x, 72, w, h - 98) + at(x + w / 2, 134, pic) + num(x + 24, 96, i + 1)
        b += T(x + w / 2, 204, head, 19, INK, 'middle', True) + TT(x + w / 2, 230, lines, 15, SOFT, 'middle')
        if i < n - 1:
            b += arrow(x + w + 5, 140, x + w + 21, 140)
    save(name, h, title, b)


def install():
    steps('install-steps', 'Three steps to your first drive', [
        ('Download', ['The file that ends in', '-setup.exe'], P('M0-32V14M-17-3L0 15L17-3M-36 14V32H36V14', AMBER, 6)),
        ('Run it', ['Windows may warn you: click', 'More info, then Run anyway'], window(P('M-14 8L-3 18L16-4', LEAF, 6))),
        ('Drive', ['Ocean Drive works offline.', 'Other places need internet'], wheel())])


def pc():
    b = ''
    for i, (big, l1, l2) in enumerate([('10 or 11', 'Windows', '64-bit'), ('16 GB', 'memory', '8 GB can be slow'),
                                       ('6 GB', 'video memory', 'a DirectX 12 card'), ('5 GB+', 'free disk', '3 GB game, 2 GB maps')]):
        x = 28 + i * 200
        b += R(x, 72, 184, 128) + T(x + 92, 116, big, 31, AMBER, 'middle', True) + T(x + 92, 146, l1, 18, INK, 'middle', True)
        b += T(x + 92, 174, l2, 15, SOFT, 'middle')
    b += T(28, 234, 'These minimums are a guess. We tested one PC: an RTX 2070 Super laptop with 32 GB memory.', 15.5, SOFT)
    save('pc-needs', 258, 'What your PC needs', b)


def glyph(k):
    f = {'A': LEAF, 'B': '#F08A7A', 'X': ICE, 'Y': AMBER}
    if k in f:
        return C(0, 0, 17, f[k]) + T(0, 6.5, k, 18, BG, 'middle', True)
    if k in ('LT', 'RT', 'LB', 'RB'):
        return R(-24, -15, 48, 30, INK, rx=8) + T(0, 6, k, 17, BG, 'middle', True)
    if k in ('L', 'R'):
        return C(0, 0, 19, KERB, INK, 3) + T(0, 6, k, 17, INK, 'middle', True)
    if k == 'pad':
        return P('M-6-18H6V-6H18V6H6V18H-6V6H-18V-6H-6Z', INK, 0, INK) + P('M9-4L14 0L9 4Z', BG, 0, BG)
    if k == 'view':
        return C(0, 0, 14, KERB, INK, 2) + R(-7, -6, 9, 8, 'none', INK, 1, 1.6) + R(-2, -2, 9, 8, KERB, INK, 1, 1.6)
    return C(0, 0, 14, KERB, INK, 2) + P('M-6-4H6M-6 0H6M-6 4H6', INK, 2)


def controller():
    def g(k, x, y, s=1):
        return at(x, y, glyph(k), s)
    b = P('M318 178Q350 160 372 172H468Q490 160 522 178Q560 208 578 300Q590 372 556 384Q532 390 500 346Q488 330 468 330H372Q352 330 340 346'
          'Q308 390 284 384Q250 372 262 300Q280 208 318 178Z', LINE, 3, PANEL)
    b += g('LT', 336, 112) + g('RT', 504, 112) + g('LB', 336, 150) + g('RB', 504, 150)
    b += g('L', 330, 224, 1.2) + g('pad', 376, 284, 1.15) + g('R', 464, 284, 1.2) + g('view', 394, 222) + g('menu', 446, 222)
    b += g('Y', 512, 194, .95) + g('X', 482, 224, .95) + g('B', 542, 224, .95) + g('A', 512, 254, .95)
    left = [('LT', 'Brake', 'Stopped: reverse'), ('LB', 'Shift down', 'Manual only'), ('L', 'Steer', ''),
            ('view', 'Back on the road', 'Hold: restart'), ('pad', 'Tune the car', 'Right, when parked')]
    right = [('RT', 'Go', ''), ('RB', 'Shift up', 'Manual only'), ('Y', 'Change camera', ''), ('B', 'Handbrake', 'Hold'),
             ('X', 'Hide the display', ''), ('menu', 'Menu', ''), ('R', 'Look around', 'Click: auto/manual')]
    for x, s, gap, a, rows in [(52, 1, 66, 'start', left), (788, -1, 48, 'end', right)]:
        for i, (k, l1, l2) in enumerate(rows):
            y = 106 + i * gap
            b += g(k, x, y) + T(x + 34 * s, y + (-1 if l2 else 6), l1, 17, INK, a, True)
            if l2:
                b += T(x + 34 * s, y + 17, l2, 14.5, SOFT, a)
    save('controller', 452, 'Xbox controller', b + T(420, 430, 'A is the clutch, only if you choose "your clutch".', 15.5, SOFT, 'middle'))


def keyboard():
    D, G, M = AMBER, ICE, LEAF
    use = {'W': (['Go'], D), 'S': (['Brake'], D), 'A': (['Left'], D), 'D': (['Right'], D), 'Space': (['Full brake'], D), 'H': (['Hand-', 'brake'], D),
           'Q': (['Shift', 'down'], G), 'E': (['Shift', 'up'], G), 'T': (['Auto/', 'manual'], G), 'Shift': (['Clutch, if yours'], G), 'L': (['Lights'], G),
           'I': (['Restart', 'engine'], G), 'C': (['Camera'], M), 'R': (['Back on', 'the road'], M), 'M': (['Sound'], M), '/': (['Find a', 'place'], M),
           'Tab': (['Menu'], M), 'F2': (['Hide', 'display'], M), 'F4': (['Tune', 'the car'], M)}

    def key(x, y, w, k):
        what, col = use.get(k, ([], None))
        c = x + (w - 6) / 2
        s = R(x, y, w - 6, 58, col or PANEL, None if col else LINE, 8, 1) + T(c, y + (36 if not col else 20 if len(what) > 1 else 27), k, 18, BG if col else '#9AA5AF', 'middle', True)
        if len(what) == 1:
            return s + T(c, y + 47, what[0], 14.5, BG, 'middle')
        return s + ''.join(T(c, y + 36 + 14 * i, t, 13.5, BG, 'middle') for i, t in enumerate(what))
    b = ''
    for x, y, keys in [(28, 70, [('Esc', 70), ('F1', 70), ('F2', 70), ('F3', 70), ('F4', 70)]),
                       (28, 138, [('Tab', 94)] + [(c, 68) for c in 'QWERTYUIOP']),
                       (28, 202, [('Caps', 112)] + [(c, 68) for c in 'ASDFGHJKL']),
                       (28, 266, [('Shift', 130)] + [(c, 66) for c in 'ZXCVBNM,./']), (242, 330, [('Space', 340)])]:
        for k, w in keys:
            b += key(x, y, w, k)
            x += w
    for x, n, c in [(418, 'Drive', D), (502, 'Gears and car', G), (652, 'View and menus', M)]:
        b += R(x, 92, 16, 16, c, rx=4) + T(x + 24, 106, n, 16)
    b += T(28, 366, 'Arrow keys also drive', 15.5, SOFT) + T(812, 366, 'Hold R: restart the drive', 15.5, SOFT, 'end')
    save('keyboard', 412, 'Keyboard', b)


def traffic():
    cols = [INK, ICE, LEAF, CORAL, SOFT, INK, ICE, CORAL]
    spots = {'Off': [], 'Reduced': [(44, 112), (166, 112), (52, 160), (204, 160)],
             'Full': [(36, 112), (86, 112), (136, 112), (186, 112), (36, 160), (80, 160), (170, 160), (212, 160)]}
    b = ''
    for i, (name, cars_) in enumerate(spots.items()):
        x = 28 + i * 268
        on = name == 'Reduced'
        b += R(x, 72, 248, 168, PANEL, AMBER if on else None, sw=3) + R(x + 14, 88, 220, 96, ROAD, rx=4) + P(f'M{x + 14} 136H{x + 234}', AMBER, 2.5)
        b += at(x + 124, 160, car(AMBER), .62)
        b += ''.join(at(x + px, py, car(c), .56, 180 if py < 136 else 0) for (px, py), c in zip(cars_, cols))
        b += T(x + 124, 218, name + (' (the default)' if on else ''), 18, INK, 'middle', True)
    save('traffic', 264, 'Pick how much traffic you want', b)


def race():
    b = R(28, 72, 382, 196) + R(430, 72, 382, 196)
    b += T(48, 102, 'On the straight: the tow', 18, AMBER, b=True) + T(450, 102, 'In a fast corner: less front grip', 18, AMBER, b=True)
    b += P('M44 190H394', KERB, 4)
    b += P('M392 130C350 126 330 122 300 126S220 134 180 130S110 126 50 136', ICE, 2.5)
    b += at(312, 188, side(CORAL)) + at(140, 188, side(AMBER))
    b += TT(48, 222, ['The car ahead cuts the air.', 'You have less drag, so you catch up.'], 15.5)
    b += P('M474 202Q590 198 640 140', ROAD, 40) + P('M474 202Q590 198 640 140', SOFT, 1.5, dash='7 8')
    b += at(632, 150, car(CORAL), .55, -52) + at(572, 190, car(AMBER), .55, -18)
    b += arrow(596, 192, 656, 196, AMBER) + T(666, 201, 'You run wide', 15.5, INK)
    b += T(450, 250, 'Back off a little, then use the next straight.', 15.5, SOFT)
    save('race-draft', 292, 'Drafting: close behind another car', b)


def starts():
    b = R(28, 72, 382, 190) + R(430, 72, 382, 190)
    b += T(48, 102, 'Rolling start', 18, AMBER, b=True) + T(450, 102, 'Standing start', 18, AMBER, b=True)
    b += R(44, 116, 350, 74, ROAD, rx=4) + R(446, 116, 350, 74, ROAD, rx=4)
    b += at(348, 145, car(AMBER) + R(-6, -8, 8, 16, '#FFF1C9', rx=3), .7) + T(348, 178, 'pace car', 14.5, INK, 'middle')
    for i, c in enumerate([CORAL, ICE, LEAF, INK, ICE, CORAL]):
        b += at(276 - (i // 2) * 72, 136 if i % 2 else 170, car(c), .6)
        b += at(706 - (i // 2) * 88 - (i % 2) * 30, 136 if i % 2 else 170, car(c), .6)
    b += P('M750 120V186', INK, 5, dash='1 9') + ''.join(C(650 + i * 26, 97, 10, '#E5533D') for i in range(5))
    b += TT(48, 218, ['Every oval, stock cars and sports cars.', 'Follow the pace car, then race.'], 15.5)
    b += TT(450, 218, ['Other race cars on road courses.', 'Five red lights. Go when they go out.'], 15.5)
    save('race-starts', 286, 'Two ways a race starts', b)


def add_car():
    steps('add-your-car', 'Add your own car', [
        ('Get a 3D car', ['A GLB file: a whole', 'car on four wheels'], at(0, 22, side(AMBER), .85)),
        ('Open the menu', ['Your car, then', 'Add your car'], window(P('M-28 0H28M-28 14H14', INK, 5))),
        ('Pick the file', ['New files in', 'Downloads are listed'], P('M-38 28V-26H-12L-3-16H38V28Z', AMBER, 5) + P('M-12 8L-2 17L16-3', LEAF, 5)),
        ('Pick a feel', ['Choose which car', 'it drives like'], wheel())])


def cars():
    pick = ['nb2001_lowered', 'mini15s', 'porsche992', 'stockcar', 'nextgenstock', 'ovalcar', 'prototype', 'gt1', 'formulacar']
    measured = {'mini15s', 'porsche992'}  # a road test stands behind all three numbers; see "sources" in the car files
    names = {'nb2001_lowered': '2001 Miata (turbo)', 'mini15s': '2015 MINI Cooper S', 'porsche992': 'Porsche 911 Carrera S'}
    cols = [('target_0_60_s', '0-60 mph', 'seconds, shorter is quicker', 7, '{:g}'),
            ('target_70_0_ft', 'Stopping from 70 mph', 'feet, shorter is better', 180, '{:.0f}'),
            ('target_skidpad_g', 'Grip in a corner', 'g, longer is better', 1.75, '{:.2f}')]
    b = ('<defs><pattern id="est" width="7" height="7" patternUnits="userSpaceOnUse" patternTransform="rotate(45)">'
         '<rect width="7" height="7" fill="#4A4232"/><rect width="2.5" height="7" fill="#F5B53F"/></pattern></defs>')
    for j, (_, n, u, _, _) in enumerate(cols):
        b += T(216 + j * 204, 82, n, 17, INK, b=True) + T(216 + j * 204, 102, u, 14.5, SOFT)
    for i, c in enumerate(pick):
        d = load('cars', c + '.json')
        y = 118 + i * 34 + (14 if i > 2 else 0)
        b += T(28, y + 17, names.get(c, d['name']), 16)
        for j, (k, _, _, top, fmt) in enumerate(cols):
            w = 140 * d[k] / top
            b += R(216 + j * 204, y + 3, w, 18, AMBER if c in measured else 'url(#est)', AMBER, 4, 1)
            b += T(216 + j * 204 + w + 8, y + 18, fmt.format(d[k]), 15.5)
    y = 118 + 9 * 34 + 38
    b += R(28, y - 13, 26, 16, AMBER, rx=4) + T(62, y, 'From a real road test', 15.5) + R(250, y - 13, 26, 16, 'url(#est)', AMBER, 4, 1) + T(284, y, 'Estimate: no road test found for this car', 15.5)
    save('cars-compare', y + 26, 'The numbers each car aims for', b)


SHORT = {'daytona': 'Daytona', 'charlotte': 'Charlotte', 'cota': 'Circuit of the Americas', 'newhampshire': 'New Hampshire', 'vir': 'Virginia International',
         'roadamerica': 'Road America', 'roadatlanta': 'Road Atlanta', 'lagunaseca': 'Laguna Seca', 'limerock': 'Lime Rock', 'midohio': 'Mid-Ohio',
         'watkinsglen': 'Watkins Glen', 'lasvegas': 'Las Vegas', 'homestead': 'Homestead'}


def tracks():
    every = load('tracks', 'tracks.json')['tracks']

    def shape(pts, scale):
        k = math.cos(math.radians(sum(p[0] for p in pts) / len(pts))) * 111320
        xs, ys = [p[1] * k for p in pts], [-p[0] * 110950 for p in pts]
        mx, my = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2
        return lambda la, lo: ((lo * k - mx) * scale, (-la * 110950 - my) * scale)

    for name, title, key, per, ch, scale in [('track-ovals', '22 ovals, all at the same scale', 'loop', 6, 146, .051),
                                             ('track-road-courses', '14 road courses, the outlines at the same scale', 'course', 4, 206, .066)]:
        ts = [t for t in every if t.get(key) and (t['kind'] == 'oval') == (key == 'loop')]
        oval = key == 'loop'
        cw = (W - 56) / per
        b = ''
        for i, t in enumerate(ts):
            cx, cy = 28 + cw * (i % per + .5), 72 + ch * (i // per)
            f = shape(t[key], scale)
            s = f(*t['start'])
            d = 'M' + 'L'.join('{:.1f} {:.1f}'.format(*f(*p)) for p in t[key]) + 'Z'
            b += R(cx - cw / 2 + 4, cy, cw - 8, ch - 8)
            b += at(cx, cy + (ch - 48) / 2, P(d, INK, 4) + C(s[0], s[1], 5.5, AMBER, PANEL, 1.5))
            sub = f"{round(t['length_mi'], 2):g} mi" + (f", {t['bank_turn_deg']:g}° bank" if oval else '')
            b += T(cx, cy + ch - 34, SHORT.get(t['id']) or t['name'].split(' ')[0], 15 if oval else 16.5, INK, 'middle', True)
            b += T(cx, cy + ch - 16, sub, 14 if oval else 15, SOFT, 'middle')
        y = 72 + ch * math.ceil(len(ts) / per) + 20
        if not oval:
            b += TT(28 + cw * 3 + 14, 72 + ch * 2 + 56, ['Also in the game:', 'Charlotte Roval', 'Indianapolis road', 'Long Beach streets'], 16)
        b += C(36, y - 5, 5.5, AMBER) + T(50, y, 'Start line. North is up. Map data © OpenStreetMap contributors.', 15, SOFT)
        save(name, y + 22, title, b)


def road_build():
    b = ''
    for i, (h, l) in enumerate([('The map line', 'where the road goes'), ('The ground', 'hills and dips'), ('Width and lanes', 'lines, kerbs, wear'), ('Your road', 'trees, houses, light')]):
        x = 28 + i * 203
        b += R(x, 72, 175, 208) + T(x + 87, 238, h, 18, INK, 'middle', True) + T(x + 87, 262, l, 15, SOFT, 'middle')
        if i < 3:
            b += arrow(x + 180, 160, x + 197, 160)
    b += P('M50 200C70 150 110 190 125 150S160 120 186 116', AMBER, 4) + ''.join(C(x, y, 5, INK) for x, y in [(50, 200), (125, 150), (186, 116)])
    b += P('M240 204V176Q266 130 296 156T350 150T398 128V204Z', LEAF, 0, '#2F5E4B') + P('M240 176Q266 130 296 156T350 150T398 128', AMBER, 4)
    b += P('M472 204L502 112H548L582 204Z', SOFT, 0, '#4A545E') + P('M527 200V116', AMBER, 3, dash='12 9') + P('M480 204L507 112M574 204L543 112', INK, 2.5)
    b += P('M645 148H804V202Q804 208 798 208H651Q645 208 645 202Z', LEAF, 0, '#2F5E4B') + P('M645 148V106Q645 100 651 100H798Q804 100 804 106V148Q760 126 724 146T645 148Z', ICE, 0, ICE)
    b += P('M680 208Q700 170 722 147H734Q748 170 776 208Z', '#4A545E', 0, '#4A545E') + P('M728 204V152', AMBER, 3, dash='10 8')
    b += tree(672, 186, .9) + tree(698, 162, .55) + tree(786, 188, 1) + tree(760, 162, .6)
    b += ''.join(num(52 + i * 203, 96, i + 1) for i in range(4))
    save('road-build', 306, 'From a line on a map to a road you can drive', b)


def sources():
    it = [('Roads', ['OpenStreetMap'], P('M-16 22L-5-22H5L16 22', INK, 3) + P('M0-14V16', AMBER, 3, dash='8 7')),
          ('Hills', ['US Geological Survey'], P('M-28 20L-8-16L4 4L12-8L28 20Z', LEAF, 3, '#2F5E4B')),
          ('Ground photos', ['USGS and USDA'], R(-24, -20, 48, 40, '#2F5E4B', INK, 4, 3) + P('M-20 12L-6-6L6 8L12 0L20 12', AMBER, 3)),
          ('Tree heights', ['Meta and WRI'], tree(-12, 22, .8) + tree(12, 22, 1.05)),
          ('Buildings', ['OpenStreetMap, Overture,', 'US Army engineers'], R(-22, -8, 20, 30, INK, rx=2) + R(2, -22, 20, 44, AMBER, rx=2) + P('M8-12H16M8-2H16M8 8H16M-17 2H-8M-17 12H-8', BG, 3)),
          ('Road wear, traffic', ['US highway records', '(FHWA)'], at(0, -10, car(AMBER), .7) + at(0, 14, car(ICE), .7)),
          ('Weather', ['Open-Meteo and NOAA'], C(8, -8, 11, AMBER) + P('M-18 16H14A9 9 0 0 0 12-2A13 13 0 0 0-12-4A10 10 0 0 0-18 16Z', INK, 0, INK)),
          ('Cars', ['Sketchfab artists', 'and CARLA'], at(0, 20, side(AMBER), .62))]
    b = ''
    for i, (n, who, pic) in enumerate(it):
        x, y = 28 + (i % 4) * 199, 72 + (i // 4) * 152
        b += R(x, y, 187, 140) + at(x + 93, y + 40, pic) + T(x + 93, y + 90, n, 17.5, INK, 'middle', True) + TT(x + 93, y + 111, who, 14.5, SOFT, 'middle', 1.25)
    save('data-sources', 392, 'Where the world comes from', b)


def how():
    top = [('Public maps', 'roads, hills, photos', P('M-26 18V-14L-9-20L9-14L26-20V12L9 18L-9 12ZM-9-20V12M9-14V18', AMBER, 3)),
           ('Map helper', 'fetches and cleans', P('M0-22V4M-10-6L0 5L10-6M-22 4V20H22V4', AMBER, 4)),
           ('Saved on your PC', 'used again next time', R(-22, -20, 44, 11, AMBER, rx=3) + R(-22, -4, 44, 11, AMBER, rx=3) + R(-22, 12, 44, 11, AMBER, rx=3)),
           ('World builder', 'builds ahead of you', P('M-20 20L-6-18H6L20 20Z', INK, 3) + P('M0-12V16', AMBER, 3, dash='7 6') + tree(-30, 14, .6) + tree(30, 14, .6))]
    bot = [('You', 'wheel, pad or keys', wheel(.65)), ('Car physics', '360 steps a second', at(0, 18, side(AMBER), .72)),
           ('Picture and sound', 'Unreal Engine 5.8', R(-30, -20, 60, 38, BG, AMBER, 4, 3) + P('M-12 26H12', AMBER, 4) + P('M-12 14L-3-10H3L12 14', INK, 2.5))]
    b = ''
    for row, y in ((top, 72), (bot, 236)):
        for i, (n, s, pic) in enumerate(row):
            x = 28 + i * 203
            b += R(x, y, 175, 136) + at(x + 87, y + 40, pic) + T(x + 87, y + 96, n, 17, INK, 'middle', True) + T(x + 87, y + 118, s, 15, SOFT, 'middle')
            if i < len(row) - 1:
                b += arrow(x + 180, y + 68, x + 197, y + 68)
    b += P('M724 208V304', AMBER, 3) + arrow(724, 304, 616, 304)
    save('how-it-works', 398, 'How OSDS works', b)


def engine():
    pulse = 'M-60 22' + ''.join(f'h8l4-{h}q6 {h - 6} 16 {h}' for h in (44, 38, 46, 40)) + 'h8'
    smooth = 'M-60 4' + 'q7.5-22 15 0t15 0' * 4
    bend = 'M-58-14H-20Q0-14 0 0T20 14H58'
    b = ''
    for i, (n, s, pic) in enumerate([('Pulses', 'each cylinder fires', P(pulse, AMBER, 3)), ('Pipes', 'long or short', P(bend, INK, 13) + P(bend, PANEL, 6)),
                                     ('Muffler', 'takes off the edge', P('M-60 0H60', INK, 8) + R(-34, -16, 68, 32, KERB, INK, 14, 3)), ('Your ears', 'inside or outside', P(smooth, LEAF, 3.5))]):
        x = 28 + i * 203
        b += R(x, 72, 175, 140) + at(x + 87, 118, pic) + T(x + 87, 176, n, 18, INK, 'middle', True) + T(x + 87, 198, s, 15, SOFT, 'middle')
        if i < 3:
            b += arrow(x + 180, 142, x + 197, 142)
    for i, n in enumerate(['+ air intake', '+ engine block', '+ turbo, if it has one']):
        b += R(231 + i * 198, 232, 185, 38, VERGE, rx=19) + T(231 + i * 198 + 92, 257, n, 16, '#FFFFFF', 'middle', True)
    save('engine-sound', 296, 'How an engine sound is made', b + T(28, 257, 'Also mixed in:', 16.5, SOFT))


def recording():
    phone = R(-9, -16, 18, 32, AMBER, rx=4) + C(0, 10, 2.5, BG)
    b = P('M40 250H800', KERB, 4) + at(490, 249, side(KERB, '#38434D'), 2.5)
    b += at(566, 156, phone) + at(212, 216, phone, 1.2) + C(566, 156, 26, 'none', AMBER) + C(212, 216, 29, 'none', AMBER)
    b += P('M566 130V100', AMBER, 2) + T(566, 90, 'Inside: middle of the dashboard', 17, INK, 'middle', True)
    b += T(28, 150, 'Outside: 1 m behind,', 17, INK, b=True) + T(28, 172, '50 cm to one side of the exhaust', 17, INK, b=True)
    b += arrow(290, 270, 218, 270, ICE, 2.5) + arrow(270, 270, 338, 270, ICE, 2.5) + T(278, 292, '1 m', 16, ICE, 'middle', True)
    b += T(28, 330, 'Hold each speed for 6 seconds, in neutral', 17, INK, b=True)
    for i, r in enumerate(['idle'] + [str(x) for x in range(1500, 7000, 500)]):
        x = 28 + i * 65.5
        b += R(x, 384 - i * 2.6, 58, 12 + i * 2.6, AMBER, rx=3) + T(x + 29, 416, r, 15, SOFT, 'middle')
    save('recording', 436, 'Where the phone goes, and what to record', b)


def materials():
    m = load('knowledge', 'materials.json')
    dust = m['dust']['albedo_linear']['value']

    def hexa(c):
        return '#' + ''.join('%02X' % round(255 * (12.92 * v if v <= .0031308 else 1.055 * v ** (1 / 2.4) - .055)) for v in (min(1, max(0, v)) for v in c))
    b = ''.join(T(300 + j * 140, 84, n, 18, INK, 'middle', True) for j, n in enumerate(['Dry', 'Wet', 'Aged', 'Dusty']))
    for i, (k, label) in enumerate([('asphalt_fresh', 'New asphalt'), ('concrete_slabs', 'Concrete road'), ('brick_common', 'Brick'), ('gravel', 'Gravel'),
                                    ('soil_bare', 'Bare soil'), ('sand_quartz_shell', 'Sand')]):
        v = m['materials']['surface:' + k]
        base = v['albedo_linear']['value']
        look = lambda o: o['albedo_linear']['value'] if 'albedo_linear' in o else [c * o['albedo_scale']['value'] for c in base]
        a = v['dusty']['amount']['value']
        y = 98 + i * 50
        b += T(28, y + 28, label, 17)
        for j, c in enumerate([base, look(v['wet']), look(v['aged']), [c * (1 - a) + d * a for c, d in zip(base, dust)]]):
            b += R(236 + j * 140, y, 128, 42, hexa(c), LINE, 6, 1) + (P(f'M390 {y + 12}h44M402 {y + 20}h22', '#AEB6BC', 3) if j == 1 else '')
    b += T(28, 426, 'From data/knowledge/materials.json. Most wet, aged and dusty values are estimates.', 15, SOFT)
    save('materials', 448, 'One surface, four looks', b)


def roadmap():
    b = P('M28 214H812', ROAD, 48) + P('M36 214H812', AMBER, 3, dash='22 16')
    for x, n, s, col, ls in [(28, '4.1', 'Out', KERB, ['Bring your own car', 'Better light and trees']),
                             (231, '4.2', 'This release', VERGE, ['Traffic, drafting', 'Stock Car 2026', 'Gas stations, lit rooms']),
                             (434, 'Next', 'Working on it', KERB, ['Cars that react to hits', 'Smoother road joins', 'More cars']),
                             (637, 'Later', 'Ideas', KERB, ['A garage', 'Qualifying', 'Faster return visits'])]:
        b += P(f'M{x + 87} 136V190', SOFT, 5) + R(x, 72, 175, 72, col, INK, 8, 2.5)
        b += T(x + 87, 106, n, 25, '#FFFFFF', 'middle', True) + T(x + 87, 130, s, 15, '#FFFFFF', 'middle') + TT(x + 87, 266, ls, 15.5, SOFT, 'middle', 1.45)
    save('roadmap', 336, 'Where OSDS is going', b + at(318, 227, car(AMBER), .75))


def building():
    def term(s):
        return R(-58, -28, 116, 56, BG, AMBER, 6, 3) + P('M-44-10L-34 0L-44 10', LEAF, 4) + T(-24, 6, s, 15.5, INK)
    steps('building-steps', 'Build OSDS yourself', [
        ('Install the tools', ['Unreal Engine 5.8.4,', 'Visual Studio, Bun'], P('M0-32V10M-15-5L0 11L15-5M-34 12V30H34V12', AMBER, 6)),
        ('Build', ['The OSDSEditor', 'target'], term('Build.bat')),
        ('Play', ['Add -game. It starts', 'on Ocean Drive'], wheel()),
        ('Test', ['scripts\\check.ps1', 'runs every test'], term('check'))])


if __name__ == '__main__':
    os.makedirs(OUT, exist_ok=True)
    for draw in (install, pc, controller, keyboard, traffic, race, starts, add_car, cars, tracks, road_build, sources, how, engine, recording, materials, roadmap, building):
        draw()
    print(len(os.listdir(OUT)), 'pictures in', OUT)
