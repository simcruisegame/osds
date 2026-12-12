"""Leaf-off broadleaf textures: bare twig clusters grown by a branching rule (no photographs).

Writes data/art/trees/cluster-twig.png (768 px, four crowns in a 2 x 2 atlas laid out like
cluster-leaf.png) and spray-twig.png (256 px, one twig up the middle like spray-leaf.png).
Run from the source root: python lab/trees/twigs.py

Why: in winter a deciduous crown is a grey-brown haze of fine twigs with the sky through it, not a
green ball (docs/research/generative-realism.md, loop 2). Colour: bark of common eastern
hardwoods in diffuse light, sRGB about (105, 95, 85) at the branch, lighter and greyer at the
tips (estimate from winter street photographs in the realism pose set).
"""
import math
import random
from pathlib import Path

from PIL import Image, ImageDraw

OUT = Path("data/art/trees")
SS = 3  # supersampling for clean thin lines


def grow(draw, rng, x, y, angle, length, width, depth, colour_at):
    if depth == 0 or length < 2 * SS or width < 0.35 * SS:
        return
    # A twig bends a little as it grows (two segments).
    bend = rng.uniform(-0.25, 0.25)
    mx = x + math.cos(angle) * length * 0.5
    my = y - math.sin(angle) * length * 0.5
    ex = mx + math.cos(angle + bend) * length * 0.5
    ey = my - math.sin(angle + bend) * length * 0.5
    col = colour_at(depth)
    draw.line([(x, y), (mx, my), (ex, ey)], fill=col, width=max(1, int(round(width))))
    # Children: 2-4, spread to both sides, shorter and thinner (Leonardo's rule for area).
    n = rng.choice([2, 2, 3, 3, 4])
    for i in range(n):
        t = rng.uniform(0.35, 1.0)
        bx = x + (ex - x) * t
        by = y + (ey - y) * t
        spread = rng.uniform(0.35, 0.85) * (1 if i % 2 == 0 else -1)
        grow(draw, rng, bx, by, angle + bend + spread, length * rng.uniform(0.55, 0.75), width * 0.68, depth - 1, colour_at)


def colour(depth, max_depth):
    # Thick wood darker and browner; fine twigs lighter, greyer (they catch sky light).
    t = 1.0 - depth / max_depth
    r = int(92 + 40 * t)
    g = int(83 + 38 * t)
    b = int(74 + 40 * t)
    return (r, g, b, 255)


def crown(size, seed):
    rng = random.Random(seed)
    img = Image.new("RGBA", (size * SS, size * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    depth = 7
    cx, cy = size * SS / 2, size * SS / 2
    # A piece of crown (the cards fill a crown mesh): twigs radiate from the middle, more upward.
    for k in range(14):
        a = 2 * math.pi * k / 14 + rng.uniform(-0.2, 0.2)
        grow(d, rng, cx + rng.uniform(-6, 6) * SS, cy + rng.uniform(-6, 6) * SS, a, size * SS * 0.17, 3.2 * SS, depth,
             lambda dd: colour(dd, depth))
    return img.resize((size, size), Image.Resampling.LANCZOS)


def spray(seed):
    rng = random.Random(seed)
    size = 256
    img = Image.new("RGBA", (size * SS, size * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    depth = 6
    grow(d, rng, size * SS / 2, size * SS - 2, math.pi / 2, size * SS * 0.42, 3.0 * SS, depth, lambda dd: colour(dd, depth))
    return img.resize((size, size), Image.Resampling.LANCZOS)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    atlas = Image.new("RGBA", (768, 768), (0, 0, 0, 0))
    for i in range(4):
        c = crown(384, 900 + i)
        atlas.alpha_composite(c, ((i % 2) * 384, (i // 2) * 384))
    atlas.save(OUT / "cluster-twig.png")
    spray(1234).save(OUT / "spray-twig.png")
    print("wrote", OUT / "cluster-twig.png", OUT / "spray-twig.png")


if __name__ == "__main__":
    main()
