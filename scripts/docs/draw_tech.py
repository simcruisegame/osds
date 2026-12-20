# Copyright OSDS contributors. All Rights Reserved.
"""Draws the "how it works" pictures of the docs: python scripts/docs/draw_tech.py  (writes docs/images/guide/tech-*.svg)"""
import math, os, random

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "docs", "images", "guide")
BG, CARD, INK, SOFT, AMBER, GREEN, DEEP, BLUE, ROAD, RED = "#1B2128", "#28313A", "#F4EFE4", "#C6CDD3", "#F5B53F", "#5FC79B", "#2F5F49", "#8CC0F2", "#4A525B", "#C8553D"


def svg(name, w, h, title, body, style=""):
    head = ('<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" viewBox="0 0 %d %d" role="img" aria-labelledby="t" font-family="Overpass, \'Segoe UI\', Arial, Helvetica, sans-serif">\n<title id="t">%s</title>\n' % (w, h, w, h, title))
    if style:
        head += "<style>@media (prefers-reduced-motion: no-preference) {%s}</style>\n" % style
    with open(os.path.join(OUT, name + ".svg"), "w", encoding="utf-8", newline="\n") as f:
        f.write(head + '<rect width="%d" height="%d" rx="16" fill="%s"/>\n' % (w, h, BG) + text(28, 46, title, 26, INK, 700) + body + "</svg>\n")


def text(x, y, s, size=16, fill=SOFT, weight=400, anchor="start"):
    return '<text x="%.1f" y="%.1f" font-size="%g" fill="%s" font-weight="%d" text-anchor="%s">%s</text>\n' % (x, y, size, fill, weight, anchor, s)


def poly(pts, fill, stroke="none", sw=1, extra=""):
    return '<polygon points="%s" fill="%s" stroke="%s" stroke-width="%g" stroke-linejoin="round" %s/>\n' % (" ".join("%.1f,%.1f" % p for p in pts), fill, stroke, sw, extra)


def arrow(x0, y0, x1, y1, col=AMBER, sw=3, head=9, extra=""):
    a = math.atan2(y1 - y0, x1 - x0)
    p = ["%.1f %.1f" % (x1 - head * math.cos(a + d), y1 - head * math.sin(a + d)) for d in (0.5, -0.5)]
    return '<path d="M%.1f %.1fL%.1f %.1fM%s L%.1f %.1fL%s" fill="none" stroke="%s" stroke-width="%g" stroke-linecap="round" stroke-linejoin="round" %s/>\n' % (x0, y0, x1, y1, p[0], x1, y1, p[1], col, sw, extra)


def mix(a, b, t):
    ca, cb = [int(a[i:i + 2], 16) for i in (1, 3, 5)], [int(b[i:i + 2], 16) for i in (1, 3, 5)]
    return "#%02X%02X%02X" % tuple(round(p + (q - p) * t) for p, q in zip(ca, cb))


def car_top(x, y, col, s=1.0):
    return ('<g transform="translate(%.1f %.1f) scale(%g)"><rect x="-17" y="-8" width="34" height="16" rx="6" fill="%s"/><rect x="-7" y="-6" width="15" height="12" rx="3" fill="%s"/></g>\n' % (x, y, s, col, BG))


def layers():
    """The same square of the world, taken apart."""
    S, N = 15.5, 10
    cx = 300

    def iso(x, y, z, base):
        return cx + (x - y) * 0.866 * S, base + (x + y) * 0.5 * S - z * S

    def plate(base, fill, stroke, op=1.0):
        return poly([iso(0, 0, 0, base), iso(N, 0, 0, base), iso(N, N, 0, base), iso(0, N, 0, base)], fill, stroke, 1.5, 'fill-opacity="%g"' % op)

    def box(x, y, w, d, h, col, base):
        a = poly([iso(x, y + d, 0, base), iso(x + w, y + d, 0, base), iso(x + w, y + d, h, base), iso(x, y + d, h, base)], mix(col, "#000000", 0.18))
        b = poly([iso(x + w, y, 0, base), iso(x + w, y + d, 0, base), iso(x + w, y + d, h, base), iso(x + w, y, h, base)], mix(col, "#000000", 0.38))
        return a + b + poly([iso(x, y, h, base), iso(x + w, y, h, base), iso(x + w, y + d, h, base), iso(x, y + d, h, base)], col)

    def road(base, line):
        o = poly([iso(0, 4.2, 0, base), iso(N, 4.2, 0, base), iso(N, 5.8, 0, base), iso(0, 5.8, 0, base)], ROAD)
        o += poly([iso(6.2, 0, 0, base), iso(7.6, 0, 0, base), iso(7.6, N, 0, base), iso(6.2, N, 0, base)], ROAD)
        if line:
            for a, b in (((0, 5), (6, 5)), ((7.8, 5), (N, 5)), ((6.9, 0), (6.9, 4)), ((6.9, 6), (6.9, N))):
                p, q = iso(*a, 0, base), iso(*b, 0, base)
                o += '<path d="M%.1f %.1fL%.1f %.1f" stroke="%s" stroke-width="2.4" stroke-dasharray="9 7"/>\n' % (*p, *q, AMBER)
        return o

    random.seed(4)
    houses = [(0.8, 1.0, 1.8, 1.6, 1.3, "#E9DCC0"), (3.5, 0.9, 1.7, 1.9, 1.1, "#B9624A"), (8.2, 1.0, 1.3, 2.0, 2.9, "#9FB4C6"), (0.9, 7.2, 2.0, 1.7, 1.2, "#D8C7A0"), (3.8, 7.0, 1.5, 1.9, 1.5, "#C8553D"), (8.2, 7.1, 1.3, 1.9, 2.2, "#E9DCC0")]
    trees = [(0.4, 3.4), (2.9, 3.3), (5.4, 3.2), (0.5, 6.5), (2.4, 6.4), (5.6, 8.7), (8.4, 3.6), (9.4, 6.5), (3.1, 9.4)]

    def tree(x, y, base):
        px, py = iso(x, y, 0, base)
        return '<path d="M%.1f %.1fv-12" stroke="#8A6B4B" stroke-width="3"/><circle cx="%.1f" cy="%.1f" r="9" fill="%s"/><circle cx="%.1f" cy="%.1f" r="5" fill="%s"/>\n' % (px, py, px, py - 18, "#3F8F6A", px - 2.5, py - 21, GREEN)

    def things(items, base):
        return "".join(f for _, f in sorted(items, key=lambda i: i[0]))

    body = ""
    gap, first = 132, 96
    rows = [("Life", "traffic, signals, sun and weather"), ("Trees and small things", "real tree heights, signs, porches"), ("Buildings", "real outlines and heights"), ("Roads", "real lines, widths and lanes"), ("Ground photo", "taken from the air, sharpened by AI"), ("Shape of the ground", "measured by the US Geological Survey")]
    n = len(rows)
    for k in range(n - 1, -1, -1):
        base = first + k * gap
        g = ""
        if k == 5:
            g += plate(base, DEEP, GREEN)
            for r in (0.9, 1.7, 2.6, 3.5):
                pts = [iso(3.9 + r * 1.15 * math.cos(a / 18 * math.pi) + 0.3 * math.sin(a / 6 * math.pi), 5 + r * math.sin(a / 18 * math.pi), 0.0, base) for a in range(36)]
                g += poly(pts, "none", GREEN, 1.8)
        elif k == 4:
            g += plate(base, "#556B4A", "#A9BFA0")
            for i in range(N):
                for j in range(N):
                    c = "#6F757A" if (4 <= j <= 5 or i in (6, 7)) else random.choice(["#5E7A4E", "#6C8656", "#4F6B45", "#857F62", "#75905F"])
                    g += poly([iso(i, j, 0, base), iso(i + 1, j, 0, base), iso(i + 1, j + 1, 0, base), iso(i, j + 1, 0, base)], c)
        elif k == 3:
            g += plate(base, CARD, "#5A6570", 0.85) + road(base, True)
        elif k == 2:
            g += plate(base, CARD, "#5A6570", 0.85) + things([(x + w + y + d, box(x, y, w, d, h, c, base)) for x, y, w, d, h, c in houses], base)
        elif k == 1:
            g += plate(base, CARD, "#5A6570", 0.85) + things([(x + y, tree(x, y, base)) for x, y in trees], base)
        else:
            g += plate(base, CARD, "#5A6570", 0.6)
            for x, y, c, d in ((1.2, 4.6, AMBER, 1), (4.2, 5.4, BLUE, -1), (6.5, 8.2, RED, 1)):
                w, l = (1.5, 0.7) if c != RED else (0.7, 1.5)
                g += box(x, y - 0.35, w, l, 0.55, c, base)
            px, py = iso(6.0, 4.0, 0, base)
            g += '<path d="M%.1f %.1fv-30" stroke="%s" stroke-width="3"/><rect x="%.1f" y="%.1f" width="11" height="26" rx="3" fill="#10151A"/><circle class="red" cx="%.1f" cy="%.1f" r="3.4" fill="%s"/><circle class="go" cx="%.1f" cy="%.1f" r="3.4" fill="%s"/>\n' % (px, py, SOFT, px - 5.5, py - 52, px, py - 46, RED, px, py - 32, GREEN)
            g += '<circle cx="%d" cy="%d" r="17" fill="%s"/>\n' % (cx - 118, base + 8, AMBER)
        body += '<g class="l%d">%s</g>\n' % (k, g)
        x0, y0 = iso(N, 0, 0, base)
        body += '<path d="M%.1f %.1fH%d" stroke="#5A6570" stroke-width="1.5"/><circle cx="%.1f" cy="%.1f" r="4" fill="%s"/>\n' % (x0 + 6, y0, 520, x0 + 6, y0, AMBER)
        body += text(530, y0 - 1, rows[k][0], 21, INK, 700) + text(530, y0 + 22, rows[k][1], 16)
    style = "".join("@keyframes f%d{0%%,%d%%{opacity:0;transform:translateY(-26px)}%d%%,94%%{opacity:1;transform:none}100%%{opacity:0}}.l%d{animation:f%d 14s ease-out infinite}" % (k, 3 + (5 - k) * 9, 11 + (5 - k) * 9, k, k) for k in range(n))
    style += "@keyframes b{0%,49%{opacity:1}50%,100%{opacity:.2}}.red{animation:b 4s infinite}.go{animation:b 4s -2s infinite}"
    svg("tech-layers", 840, first + (n - 1) * gap + 180, "One square of America, layer by layer", body, style)


def ahead():
    """Squares of map get ready before the car arrives, and stay saved behind it."""
    T, X0, Y0, cols, secs = 88, 24, 92, 9, 16.0
    run = cols * T
    css, body = "", ""
    idle, work, ready, saved = "#222A32", "#8A6A22", "#2F5F49", "#2B4157"
    still = 4 * T + 44  # where the car stands in a picture without motion
    for c in range(cols):
        def at(dx):  # the moment (percent) the car is dx before this column's left edge
            return min(100.0, max(0.0, (c * T - dx) / run * 100))
        a, b, d = at(2.6 * T), at(1.35 * T), at(-2.0 * T)
        keys = [(0, idle if a > 0 else work if b > 0 else ready), (a, idle if a > 0 else work if b > 0 else ready), (min(100, a + 1.5), work if b > 0 else ready), (b, work if b > 0 else ready), (min(100, b + 1.5), ready), (d, ready), (min(100, d + 2), saved if d < 100 else ready), (100, saved if d < 100 else ready)]
        css += "@keyframes c%d{%s}.c%d{animation:c%d %gs linear infinite}" % (c, "".join("%.1f%%{fill:%s}" % k for k in keys), c, c, secs)
        off = c * T - still
        fill = idle if off > 2.6 * T else work if off > 1.35 * T else ready if off > -2.0 * T else saved
        for r in range(3):
            body += '<rect class="c%d" x="%d" y="%d" width="%d" height="%d" rx="7" fill="%s"/>\n' % (c, X0 + c * T + 2, Y0 + r * T + 2, T - 4, T - 4, fill)
    y = Y0 + 1.5 * T
    body += '<rect x="%d" y="%.1f" width="%d" height="26" fill="%s"/><path d="M%d %.1fH%d" stroke="%s" stroke-width="2.5" stroke-dasharray="14 10"/>\n' % (X0, y - 13, run, ROAD, X0, y, X0 + run, AMBER)
    body += '<g class="car" transform="translate(%d 0)">' % still + car_top(X0, y + 6, INK, 0.95) + "</g>\n"
    css += "@keyframes go{from{transform:translateX(0)}to{transform:translateX(%dpx)}}.car{animation:go %gs linear infinite}" % (run, secs)
    ly = Y0 + 3 * T + 40
    for x, col, name, note in ((28, work, "Being built", "in good time"), (230, ready, "Ready", "all around you"), (432, saved, "Saved", "quick next time"), (634, idle, "Not needed yet", "nothing to download")):
        body += '<rect x="%d" y="%d" width="26" height="26" rx="6" fill="%s" stroke="#5A6570"/>' % (x, ly - 18, col) + text(x + 38, ly - 2, name, 18, INK, 700) + text(x + 38, ly + 20, note, 15)
    svg("tech-ahead", 840, ly + 46, "The road is ready before you get there", body, css)


def house(x, y, wall, roof, trim):
    return ('<g transform="translate(%d %d)"><path d="M-74 0V-58H74V0Z" fill="%s"/><path d="M-86-56L-58-96H58L86-56Z" fill="%s"/><rect x="-14" y="-42" width="26" height="42" fill="%s"/>'
            '<g fill="#BBD7EE" stroke="%s" stroke-width="4"><rect x="-58" y="-42" width="28" height="24"/><rect x="30" y="-42" width="28" height="24"/></g></g>\n' % (x, y, wall, roof, trim, trim))


def knows():
    """Clues in, a likely street out."""
    def clue(x, y, a, b):
        return '<rect x="%d" y="%d" width="208" height="46" rx="23" fill="%s" stroke="#5A6570"/><circle cx="%d" cy="%d" r="6" fill="%s"/>' % (x, y, CARD, x + 22, y + 23, AMBER) + text(x + 38, y + 29, "%s: <tspan font-weight=\"700\" fill=\"%s\">%s</tspan>" % (a, INK, b), 16)

    def row(y, clues, scene, foot):
        o = "".join(clue(28, y + 14 + i * 56, *c) for i, c in enumerate(clues))
        for i in range(len(clues)):
            o += '<path d="M240 %dC290 %d 290 %d 318 %d" fill="none" stroke="%s" stroke-width="2.5" class="flow" stroke-dasharray="6 7"/>\n' % (y + 37 + i * 56, y + 37 + i * 56, y + 93, y + 93, AMBER)
        o += '<circle cx="360" cy="%d" r="41" fill="%s" stroke="%s" stroke-width="3"/>' % (y + 93, CARD, AMBER) + text(360, y + 90, "What fits", 15, INK, 700, "middle") + text(360, y + 108, "here?", 15, INK, 700, "middle")
        o += arrow(408, y + 93, 440, y + 93)
        return o + '<g transform="translate(452 %d)"><clipPath id="c%d"><rect width="360" height="186" rx="12"/></clipPath><g clip-path="url(#c%d)">%s</g></g>\n' % (y, y, y, scene) + text(632, y + 210, foot, 16, SOFT, 400, "middle")

    sky = '<rect width="360" height="186" fill="#8CC0F2"/>'
    palm = '<g transform="translate(%d 150)"><path d="M0 0Q6-44 0-86" stroke="#8A6B4B" stroke-width="7" fill="none"/><g fill="none" stroke="#3F8F6A" stroke-width="7" stroke-linecap="round"><path d="M0-86Q-24-104-42-82M0-86Q24-104 42-82M0-86Q-14-112-30-114M0-86Q14-112 30-114"/></g></g>'
    chair = '<g transform="translate(%d 158)" stroke="%s" stroke-width="4" fill="none" stroke-linecap="round"><path d="M-9 0V-24M-9-12H9V0"/></g>'
    florida = sky + '<rect y="150" width="360" height="36" fill="#7FA864"/>' + palm % 48 + house(190, 152, "#F2D9B8", "#C8553D", "#FFFFFF") + chair % (106, "#FFFFFF") + chair % (278, "#FFFFFF") + '<circle cx="322" cy="34" r="17" fill="#F5B53F"/>'
    gas = sky + '<rect y="146" width="360" height="40" fill="#6F757A"/><rect x="214" y="84" width="126" height="62" fill="#E9DCC0"/><g fill="#BBD7EE"><rect x="226" y="102" width="38" height="30"/><rect x="290" y="102" width="38" height="30"/></g>' \
        '<rect x="24" y="50" width="176" height="24" rx="3" fill="#1F7A57"/><rect x="24" y="66" width="176" height="8" fill="#F4EFE4"/><path d="M52 74V150M172 74V150" stroke="#C6CDD3" stroke-width="6"/><g fill="#C8553D"><rect x="84" y="114" width="20" height="36" rx="3"/><rect x="124" y="114" width="20" height="36" rx="3"/></g><g fill="#F4EFE4"><rect x="88" y="119" width="12" height="9"/><rect x="128" y="119" width="12" height="9"/></g>' + text(112, 63, "Main St Gas", 13, "#FFFFFF", 700, "middle") + '<path d="M226 84H340" stroke="#1F7A57" stroke-width="9"/>'
    body = row(76, [("Where", "Florida"), ("Weather", "hot and wet"), ("What", "a small house")], florida, "Palms, white trim, chairs on the porch")
    body += row(326, [("Map", "fuel station"), ("Name", "Main St Gas"), ("Shape", "long canopy")], gas, "A canopy, pumps and the name over them")
    body += '<rect x="28" y="566" width="784" height="54" rx="10" fill="%s"/>' % CARD + text(420, 599, "What is on the map always wins. The game only guesses what nobody has mapped.", 17, INK, 700, "middle")
    svg("tech-knows", 840, 644, "How the game knows what belongs there", body, "@keyframes d{to{stroke-dashoffset:-26}}.flow{animation:d 1.6s linear infinite}")


def physics():
    """Forces on the car, and how often they are worked out."""
    b = '<rect x="28" y="72" width="784" height="262" rx="12" fill="%s"/><path d="M28 290H812V322Q812 334 800 334H40Q28 334 28 322Z" fill="%s"/><path d="M40 312H800" stroke="%s" stroke-width="3" stroke-dasharray="26 20" class="lane"/>\n' % (CARD, ROAD, AMBER)
    b += '<g transform="translate(420 288)"><path d="M-168-26Q-172-62-132-70L-86-76Q-50-118 4-118Q60-118 98-76L146-66Q172-60 170-26Z" fill="%s"/><path d="M-70-78Q-42-106-4-106V-78ZM8-106Q52-106 80-78H8Z" fill="%s"/>' % (RED, BG)
    for x in (-104, 104):
        b += '<g transform="translate(%d -24)"><circle r="26" fill="#10151A"/><g class="w"><circle r="14" fill="%s"/><path d="M-14 0H14M0-14V14" stroke="#10151A" stroke-width="3"/></g></g>' % (x, SOFT)
    b += "</g>\n"
    def tag(x, y, s, n, anchor="middle"):
        return text(x, y, s, 17, INK, 700, anchor) + text(x, y + 19, n, 14, SOFT, 400, anchor)
    b += arrow(676, 192, 606, 192, BLUE, 5, 14) + arrow(676, 214, 612, 214, BLUE, 5, 14) + tag(742, 196, "Air", "holds you back")
    b += arrow(420, 126, 420, 164, BLUE, 5, 14) + tag(420, 96, "Air, weight and load", "press the tires down")
    b += arrow(292, 282, 226, 282, GREEN, 5, 14, 'transform="rotate(180 259 282)"') + tag(120, 252, "Tires", "grip, slip and warm up")
    b += '<path d="M316 236l-8-6 16-8-16-8 16-8-8-6" fill="none" stroke="%s" stroke-width="4" stroke-linejoin="round"/><path d="M524 236l-8-6 16-8-16-8 16-8-8-6" fill="none" stroke="%s" stroke-width="4" stroke-linejoin="round"/>' % (AMBER, AMBER) + tag(120, 160, "Springs", "let the body lean")
    b += '<path d="M176 168L302 212" stroke="%s" stroke-width="1.5"/>\n' % AMBER
    b += text(28, 376, "One sixtieth of a second", 20, INK, 700) + text(812, 376, "360 times a second", 20, AMBER, 700, "end")
    b += '<rect x="28" y="392" width="784" height="46" rx="8" fill="%s"/>' % BLUE + text(420, 421, "1 picture on your screen", 18, BG, 700, "middle")
    for i in range(6):
        x = 28 + i * 131.6
        b += '<rect class="s s%d" x="%.1f" y="448" width="126" height="46" rx="8" fill="%s"/>' % (i, x, AMBER) + text(x + 63, 477, "car, step %d" % (i + 1), 16, BG, 700, "middle")
    css = "@keyframes p{0%,100%{opacity:.35}12%{opacity:1}30%{opacity:.35}}.s{animation:p 3s infinite}" + "".join(".s%d{animation-delay:%.2fs}" % (i, i * 0.5) for i in range(6))
    css += "@keyframes r{to{transform:rotate(360deg)}}.w{animation:r 1.2s linear infinite}@keyframes l{to{stroke-dashoffset:46}}.lane{animation:l .5s linear infinite}"
    svg("tech-physics", 840, 520, "The car is worked out six times for every picture", b, css)


layers(); ahead(); knows(); physics()
print("drawn")
