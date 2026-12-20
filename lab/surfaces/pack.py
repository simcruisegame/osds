"""Pack the picked AI-painted wear tiles (paint.py) into the atlas the surface shaders read. CPU only, some seconds.

Each tile becomes a ratio round 1: the picture divided by its own broad tone, so a surface keeps the colour the map,
the photograph or the survey gave it and the tile only adds what wears it. Unlike the detail kit (lab/detail-kit), the
half-metre to three-metre marks are kept: they are the point.

    python pack.py --raw D:/aiwork/surfaces

data/art/surfaces/wear.png: 2048 x 2048, 4 x 4 tiles of 512 px (480 and a 16 px wrapped border). RGB = ratio / 2, sRGB
encoded (the game makes every texture sRGB); A = how light the spot is, 0 to 1, its tile's median at 0.5 (worn and dry
high, stained and damp low), linear: the shaders take the shine from it.
"""
import argparse, json, os

import numpy as np
from PIL import Image

from paint import MODEL, NEGATIVE, SEED0, STRENGTH, TILES, VAE

CELL, PAD = 512, 16
INNER = CELL - 2 * PAD
LUM = np.array([0.2126, 0.7152, 0.0722])
# How far a tile may move a surface (darker, lighter) and how much of its own colour it keeps (estimates).
LIMITS = {"stucco": (0.55, 1.25, 0.6), "concrete": (0.50, 1.35, 0.5), "peeling": (0.50, 1.40, 0.7), "soot": (0.45, 1.30, 0.5)}
ROADS, LAND = (0.50, 1.40, 0.4), (0.50, 1.60, 0.35)


def to_linear(x):
    return np.where(x <= 0.04045, x / 12.92, ((x + 0.055) / 1.055) ** 2.4)


def to_srgb(x):
    x = np.clip(x, 0, 1)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * x ** (1 / 2.4) - 0.055)


def blur(a, sigma):
    """A Gaussian blur that wraps round the edges."""
    f = np.exp(-2 * (np.pi * sigma * np.fft.fftfreq(a.shape[0])) ** 2)
    return np.fft.ifft2(np.fft.fft2(a) * np.outer(f, f)).real


def tile(path, lo, hi, chroma):
    lin = to_linear(np.asarray(Image.open(path).convert("RGB").resize((INNER, INNER), Image.LANCZOS), dtype=np.float64) / 255)
    broad = np.stack([blur(lin[..., c], INNER / 5) for c in range(3)], -1)
    ratio = lin / np.maximum(broad, 1e-4)
    lum = ratio @ LUM
    tint = 1 + (ratio / np.maximum(lum[..., None], 1e-4) - 1) * chroma
    l0, l1 = np.log(lo), np.log(hi)
    for _ in range(4):
        ln = np.log(np.maximum(lum / lum.mean(), 1e-4))
        lum = np.exp(np.where(ln > 0, l1 * np.tanh(ln / l1), l0 * np.tanh(ln / l0)))
    lum /= lum.mean()
    light = np.argsort(np.argsort(blur(lum, 1.0).ravel())).reshape(lum.shape) / lum.size
    return np.clip(lum[..., None] * tint, 0.02, 1.98), light, lum


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--raw", default="D:/aiwork/surfaces")
    ap.add_argument("--out", default=os.path.join(here, "..", "..", "data", "art", "surfaces"))
    a = ap.parse_args()
    picks = json.load(open(os.path.join(here, "picks.json")))
    sheet = np.zeros((4 * CELL, 4 * CELL, 4))
    sheet[..., :3], sheet[..., 3] = 0.5, 0.5
    rows = []
    for i, (name, scan, what, view, metres) in enumerate(TILES):
        take = picks[name]
        limits = LIMITS.get(name, ROADS if "pavement" in view else LAND)
        # A take of -1 is the scan itself, where the model's repaint was no better.
        ratio, light, lum = tile(os.path.join(a.raw, f"{name}-{take}.png" if take >= 0 else f"scans/{scan}.jpg"), *limits)
        y, x = i // 4 * CELL, i % 4 * CELL
        wrap = lambda m: np.pad(m, ((PAD, PAD), (PAD, PAD)) + ((0, 0),) * (m.ndim - 2), mode="wrap")
        sheet[y:y + CELL, x:x + CELL, :3] = wrap(ratio * 0.5)
        sheet[y:y + CELL, x:x + CELL, 3] = wrap(light)
        rows.append({"tile": i, "name": name, "scan": f"polyhaven/{scan}", "metres": metres, **({"prompt": f"{what}, {view}", "seed": SEED0 + i + 100 * take, "strength": STRENGTH[take]} if take >= 0 else {"as_scanned": True}),
                     "p5": round(float(np.percentile(lum, 5)), 3), "p95": round(float(np.percentile(lum, 95)), 3)})
    os.makedirs(a.out, exist_ok=True)
    px = np.concatenate([to_srgb(sheet[..., :3]), sheet[..., 3:]], -1)
    Image.fromarray((px * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(a.out, "wear.png"), optimize=True)
    json.dump({"model": MODEL, "licence": "CreativeML Open RAIL++-M", "decoder": VAE, "steps": 26, "guidance": 5.5, "negative": NEGATIVE, "tiles": rows},
              open(os.path.join(a.out, "wear.json"), "w"), indent=1)
    for r in rows:
        print(r["tile"], r["name"], r["p5"], r["p95"])


if __name__ == "__main__":
    main()
