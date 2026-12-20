"""Draws the two number pictures of the docs: python scripts/docs/draw_numbers.py
docs/images/guide/car-test-sheet.svg: our cars against the road tests (bench results and targets: docs/reference/cars.md)
docs/images/guide/car-dyno.svg: horsepower from each car's own torque curve (data/cars/<id>.json)"""
import json, os
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
BG, PAN, INK, SOFT, GRID = "#1B2128", "#28313A", "#F4EFE4", "#C6CDD3", "#3C4650"
OSDS, REAL = "#C98A1B", "#4E9BE6"


def text(x, y, s, size=16, fill=SOFT, weight=400, anchor="start"):
    return '<text x="%.1f" y="%.1f" font-size="%s" fill="%s" font-weight="%d" text-anchor="%s">%s</text>' % (x, y, size, fill, weight, anchor, s)


def save(name, h, title, body, desc):
    head = '<svg xmlns="http://www.w3.org/2000/svg" width="840" height="%d" viewBox="0 0 840 %d" role="img" aria-labelledby="t d" font-family="Overpass, \'Segoe UI\', Arial, Helvetica, sans-serif">\n<title id="t">%s</title><desc id="d">%s</desc>\n<rect width="840" height="%d" rx="16" fill="%s"/>\n' % (h, h, title, desc, h, BG)
    with open(os.path.join(ROOT, "docs", "images", "guide", name + ".svg"), "w", encoding="utf-8", newline="\n") as f:
        f.write(head + text(28, 46, title, 26, INK, 700) + "\n" + body + "</svg>\n")


def bar(x, y, w, h, col):
    """A bar from a flat baseline on the left to a rounded end."""
    return '<path d="M%.1f %.1fH%.1fq4 0 4 4V%.1fq0 4-4 4H%.1fZ" fill="%s"/>' % (x, y, x + w - 4, y + h - 4, x, col)


def sheet():
    cars = ["911 Carrera S", "MINI Cooper S", "1999 Miata"]
    tests = [("0 to 60 mph", "seconds, lower is quicker", 9.0, "%.1f s", [(3.13, 3.0), (6.74, 6.6), (7.99, 7.97)]),
             ("70 to 0 mph", "feet, lower stops shorter", 200.0, "%.0f ft", [(134.1, 136), (176.7, 172), (172.9, 173)]),
             ("Cornering", "g, higher holds harder", 1.2, "%.2f g", [(1.065, 1.06), (0.901, 0.91), (0.884, 0.89)])]
    b = '<rect x="452" y="31" width="16" height="16" rx="3" fill="%s"/>' % OSDS + text(476, 45, "In the game", 15) + '<rect x="590" y="31" width="16" height="16" rx="3" fill="%s"/>' % REAL + text(614, 45, "Real car, magazine test", 15) + "\n"
    for i, (name, unit, top, fmt, rows) in enumerate(tests):
        x = 28 + i * 266
        b += '<rect x="%d" y="68" width="252" height="322" rx="12" fill="%s"/>' % (x, PAN) + text(x + 18, 99, name, 19, INK, 700) + text(x + 18, 120, unit, 13.5) + "\n"
        for j, (ours, real) in enumerate(rows):
            y = 150 + j * 80
            b += text(x + 18, y, cars[j], 14.5, INK, 700)
            for k, (v, c) in enumerate(((ours, OSDS), (real, REAL))):
                w = 158 * v / top
                b += bar(x + 18, y + 9 + k * 22, w, 20, c) + text(x + 26 + w, y + 24 + k * 22, fmt % v, 14.5, INK)
            b += "\n"
    save("car-test-sheet", 412, "We test our cars like a magazine", b, "Zero to sixty, braking from 70 and cornering grip for three cars, in the game and in real road tests.")


def dyno():
    cars = [("nextgenstock", "Stock car", "#D55181"), ("porsche992", "911 Carrera S", "#4E9BE6"), ("nb2001_lowered", "Turbo Miata", "#C98A1B")]
    X, Y = lambda r: 76 + r * 600 / 10000, lambda h: 352 - h * 268 / 800
    b = '<rect x="28" y="68" width="784" height="334" rx="12" fill="%s"/>\n' % PAN
    for h in range(0, 801, 200):
        b += '<path d="M76 %.1fH676" stroke="%s" stroke-width="1"/>' % (Y(h), GRID) + text(66, Y(h) + 5, h, 13.5, SOFT, 400, "end")
    for r in range(0, 10001, 2000):
        b += text(X(r), 374, "{:,}".format(r), 13.5, SOFT, 400, "middle")
    b += text(676, 393, "engine speed, rpm", 13.5, SOFT, 400, "end") + text(76, 88, "horsepower", 13.5) + "\n"
    for car, name, col in cars:
        with open(os.path.join(ROOT, "data", "cars", car + ".json"), encoding="utf-8") as f:
            curve = find(json.load(f), "torque_curve")
        pts = []
        for (r0, t0), (r1, t1) in zip(curve, curve[1:]):
            pts += [(r0 + (r1 - r0) * k / 12, t0 + (t1 - t0) * k / 12) for k in range(12)]
        pts = [(r, t * r / 7120.8) for r, t in pts + [tuple(curve[-1])]]  # N m x rpm to SAE horsepower
        top = max(pts, key=lambda p: p[1])
        b += '<path d="M%s" fill="none" stroke="%s" stroke-width="3" stroke-linejoin="round" stroke-linecap="round"/>' % ("L".join("%.1f %.1f" % (X(r), Y(h)) for r, h in pts), col)
        b += '<circle cx="%.1f" cy="%.1f" r="6" fill="%s" stroke="%s" stroke-width="2"/>' % (X(top[0]), Y(top[1]), col, PAN)
        ex, ey = X(pts[-1][0]) + 12, Y(pts[-1][1])
        b += text(ex, ey + 2, name, 15.5, INK, 700) + text(ex, ey + 20, "%d hp at %s" % (round(top[1]), "{:,}".format(int(round(top[0], -2)))), 13.5) + "\n"
        print(name, top)
    save("car-dyno", 424, "Every engine has its own curve", b, "Horsepower against engine speed for three of the cars.")


def find(d, key):
    if key in d:
        return d[key]
    for v in d.values():
        if isinstance(v, dict):
            r = find(v, key)
            if r:
                return r
    return None


sheet(); dyno()
