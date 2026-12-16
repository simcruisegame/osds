"""Draw the tree leaf art: cluster-leaf.png, cluster-pine.png, spray-leaf.png, spray-pine.png.

Our own drawing from simple botany rules, no photographs: ovate leaves on alternate twigs, pine needles in
bundles round a shoot. Until 2026-12-15 the clusters were smudged photo stamps whose light and dark (0.31x to
1.9x) was baked in, so every card read as a painted shard. Here only the leaf's own colour varies (about +-15 %)
and the light comes from the game. Leaf 11-16 cm (the top of the common eastern US broadleaves' 5-15 cm, USDA PLANTS,
so a leaf still shows at 10 m) and needle 8 cm long (estimate), on a card about 1.7 m wide.

Each sheet keeps its earlier layout (the meshes' texture coordinates: four clusters, 2 x 2) and its earlier mean
colour (linear, alpha weighted), which the leaf tint in OsdsTrees.cpp is set for.

Run from the repository root: python lab/leaf_art.py
"""
import math
import random
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

OUT = Path("data/art/trees")
SS = 3  # supersampling
MEAN = {"leaf": (0.064, 0.087, 0.020), "pine": (0.038, 0.066, 0.024)}


def rgb(c, k):
    return tuple(int(max(0, min(255, v * k))) for v in c) + (255,)


def leaf(d, x, y, ang, length, width, col, rng):
    """One ovate leaf, its two halves a little apart in tone (the fold along the midrib) and the midrib itself."""
    ca, sa = math.cos(ang), math.sin(ang)
    P = lambda t, s: (x + ca * t * length - sa * s * width, y + sa * t * length + ca * s * width)
    prof = [(0.0, 0.0), (0.08, 0.18), (0.22, 0.40), (0.40, 0.5), (0.60, 0.42), (0.80, 0.22), (0.93, 0.07), (1.0, 0.0)]
    bend = rng.uniform(-0.12, 0.12)
    c = lambda t: bend * math.sin(math.pi * t)
    mid = [P(t, c(t)) for t, _ in prof]
    a = [P(t, c(t) + s) for t, s in prof]
    b = [P(t, c(t) - s) for t, s in prof]
    fold = rng.uniform(0.05, 0.13) * rng.choice((-1, 1))
    d.polygon(a + mid[::-1], fill=rgb(col, 1 + fold))
    d.polygon(b + mid[::-1], fill=rgb(col, 1 - fold))
    d.line(mid[:-1], fill=rgb(col, 1.22), width=max(1, round(width * 0.05)))


def green(rng, kind, depth):
    """A leaf's own colour: mostly one green, a few yellower or browner; deeper in the cluster a little darker."""
    if kind == "leaf":
        base = [(92, 118, 52), (84, 112, 50), (102, 124, 54), (112, 126, 52)][min(3, int(abs(rng.gauss(0, 1.1))))]
        if rng.random() < 0.015:
            base = (138, 124, 58)
    else:
        base = [(70, 98, 58), (64, 92, 56), (78, 104, 60)][min(2, int(abs(rng.gauss(0, 1.0))))]
    k = (0.62 + 0.38 * depth) * rng.uniform(0.78, 1.22)  # each leaf its own tone, or a clump reads as one smear
    return tuple(v * k for v in base)


def needles(d, x0, y0, x1, y1, px_m, col, rng):
    """A pine shoot: needles in bundles all round the last part of a twig, pointing forward."""
    ang = math.atan2(y1 - y0, x1 - x0)
    L = math.hypot(x1 - x0, y1 - y0)
    n = max(10, int(L / px_m / 0.0042))
    d.line([(x0, y0), (x1, y1)], fill=(92, 74, 50, 255), width=max(1, round(0.005 * px_m)))
    for i in range(n):
        t = 0.12 + 0.88 * i / n
        side = rng.uniform(-1, 1)
        a = ang + side * rng.uniform(0.55, 1.05)
        l = rng.uniform(0.06, 0.09) * px_m * (1.0 - 0.25 * abs(side))
        bx, by = x0 + (x1 - x0) * t, y0 + (y1 - y0) * t
        d.line([(bx, by), (bx + math.cos(a) * l, by + math.sin(a) * l)], fill=rgb(col, rng.uniform(0.82, 1.2)), width=max(1, round(0.0034 * px_m)))


def cluster(kind, span, rng):
    S = span * SS
    px_m = S / 1.7
    im = Image.new("RGBA", (S, S))
    d = ImageDraw.Draw(im)
    cx = cy = S / 2
    layers = 3
    for k in range(layers):
        depth = k / (layers - 1)
        arms = rng.randint(6, 8) if kind == "leaf" else rng.randint(8, 10)
        for j in range(arms):
            a0 = math.tau * (j + rng.uniform(-0.35, 0.35)) / arms + k * 0.7
            reach = S * (rng.uniform(0.30, 0.475) if k < 3 else rng.uniform(0.14, 0.34))
            pts = [(cx + rng.uniform(-.05, .05) * S, cy + rng.uniform(-.05, .05) * S)]
            a = a0
            for _ in range(7):
                a += rng.uniform(-0.22, 0.22)
                pts.append((pts[-1][0] + math.cos(a) * reach / 7, pts[-1][1] + math.sin(a) * reach / 7))
            d.line(pts, fill=(84, 72, 50, 255), width=max(1, round(0.008 * px_m)))
            for s in range(2, len(pts)):
                px, py = pts[s]
                h = math.atan2(py - pts[s - 1][1], px - pts[s - 1][0])
                for side in (-1, 1):
                    if kind == "leaf":
                        b = h + side * rng.uniform(0.5, 1.1)
                        tw = rng.uniform(0.05, 0.14) * px_m
                        qx, qy = px + math.cos(b) * tw, py + math.sin(b) * tw
                        d.line([(px, py), (qx, qy)], fill=(96, 92, 54, 255), width=max(1, round(0.004 * px_m)))
                        for _ in range(2):
                            l = rng.uniform(0.11, 0.16) * px_m
                            leaf(d, qx, qy, b + rng.uniform(-1.0, 1.0), l, l * rng.uniform(0.42, 0.60), green(rng, kind, depth), rng)
                    else:
                        b = h + side * rng.uniform(0.45, 0.85)
                        l = rng.uniform(0.09, 0.17) * px_m
                        needles(d, px, py, px + math.cos(b) * l, py + math.sin(b) * l, px_m, green(rng, kind, depth), rng)
            if kind == "pine":
                needles(d, *pts[-2], *pts[-1], px_m, green(rng, kind, depth), rng)
    return im.resize((span, span), Image.Resampling.BOX)


def spray(kind, size, rng):
    """One twig growing up the sheet from the middle of its foot."""
    S = size * SS
    px_m = S / 0.75
    im = Image.new("RGBA", (S, S))
    d = ImageDraw.Draw(im)
    n = 15
    stem = [(S * (0.5 + 0.014 * math.sin(i * 1.1)), S * (0.995 - 0.90 * i / n)) for i in range(n + 1)]
    for i in range(1, n + 1):
        x, y = stem[i]
        taper = math.sin(math.pi * min(1.0, 0.16 + 0.84 * i / n)) ** 0.5
        for side in (-1, 1):
            if i == n and side > 0:
                continue
            b = -math.pi / 2 + side * rng.uniform(0.75, 1.05) * (0.0 if i == n else 1.0)
            L = S * 0.34 * max(0.25, taper) * rng.uniform(0.8, 1.1)
            ex, ey = x + math.cos(b) * L, y + math.sin(b) * L
            if kind == "pine":
                needles(d, x, y, ex, ey, px_m, green(rng, kind, rng.uniform(0.4, 1)), rng)
            else:
                d.line([(x, y), (ex, ey)], fill=(98, 88, 54, 255), width=max(1, round(0.004 * px_m)))
                for t in (0.35, 0.6, 0.82, 1.0):
                    for s2 in (-1, 1):
                        l = rng.uniform(0.06, 0.095) * px_m
                        leaf(d, x + (ex - x) * t, y + (ey - y) * t, b + s2 * rng.uniform(0.3, 0.95), l, l * rng.uniform(0.42, 0.58), green(rng, kind, rng.uniform(0.3, 1)), rng)
    d.line(stem, fill=(98, 82, 54, 255), width=max(1, round(0.007 * px_m)))
    # Leaves (or needles) over the stem itself: without them every spray showed the same bare ladder down its middle.
    for i in range(2, n + 1):
        x, y = stem[i]
        for _ in range(3):
            b = -math.pi / 2 + rng.uniform(-1.2, 1.2)
            if kind == "pine":
                L = rng.uniform(0.07, 0.11) * px_m
                needles(d, x, y, x + math.cos(b) * L, y + math.sin(b) * L, px_m, green(rng, kind, rng.uniform(0.5, 1)), rng)
            else:
                l = rng.uniform(0.06, 0.095) * px_m
                leaf(d, x + rng.uniform(-0.05, 0.05) * S, y + rng.uniform(-0.03, 0.03) * S, b, l, l * rng.uniform(0.42, 0.58), green(rng, kind, rng.uniform(0.5, 1)), rng)
    return im.resize((size, size), Image.Resampling.BOX)


def to_linear(v):
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)


def to_srgb(v):
    return np.where(v <= 0.0031308, v * 12.92, 1.055 * np.maximum(v, 0) ** (1 / 2.4) - 0.055)


def finish(im, mean):
    """Scale each channel so the sheet keeps the mean colour the game's tint expects."""
    px = np.asarray(im, np.float32) / 255
    a = px[..., 3:4]
    lin = to_linear(px[..., :3])
    for _ in range(4):
        got = (lin * a).sum((0, 1)) / a.sum()
        lin = np.clip(lin * np.asarray(mean) / got, 0, 1)
    out = np.concatenate([to_srgb(lin), a], -1)
    return Image.fromarray((out * 255 + 0.5).astype(np.uint8), "RGBA"), float((a > 0.3).mean())


def main():
    for kind in ("leaf", "pine"):
        rng = random.Random(40 if kind == "leaf" else 41)
        sheet = Image.new("RGBA", (1536, 1536))
        for q in range(4):
            sheet.paste(cluster(kind, 768, rng), (768 * (q % 2), 768 * (q // 2)))
        sheet, cover = finish(sheet, MEAN[kind])
        sheet.save(OUT / f"cluster-{kind}.png", optimize=True)
        sp, sc = finish(spray(kind, 512, rng), MEAN[kind])
        sp.save(OUT / f"spray-{kind}.png", optimize=True)
        print(f"{kind}: cluster covers {cover:.2f}, spray {sc:.2f}")


if __name__ == "__main__":
    main()
