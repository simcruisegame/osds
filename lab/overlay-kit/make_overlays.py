"""Cut the overlay kit's layers out of the generated photographs and pack the atlas (CPU only).

Each photograph shows one layer (cracks, tar, sand, leaves...) on a plain surface. The plain
surface is estimated as a wide median of the photograph; a pixel belongs to the layer as far as
it departs from that surface (colour distance in a perceptual space, smoothed). The layer keeps
its own colour (tar is black, sand is pale) as a ratio to the plain surface's mean, so the game
lays it over any surface of that kind at the surface's own brightness. Tileable by the windowed
half-period blend (as make_kit.py), so the shader can repeat a layer without seams.

Output (data/art/overlay-kit/):
  overlay-albedo.png  2048 x 2048, 4 x 4 cells of 512 px (480 px + 16 px wrapped border),
                      RGB = layer colour / plain-surface mean, x 0.5 (0..2 -> 0..1), A = coverage.
  overlay-normal.png  same layout; RG = normal x, y (0.5 flat), B = 1, A = height.
  overlay.json        cell layout, names, coverage share per layer.
Usage: python make_overlays.py --raw raw --out ../../data/art/overlay-kit
"""
import argparse, json, os
import numpy as np
from PIL import Image
from scipy import ndimage

CELL, PAD = 512, 16
INNER = CELL - 2 * PAD
GRID = 4
W_LUM = np.array([0.2126, 0.7152, 0.0722])


def srgb_to_linear(x):
    return np.where(x <= 0.04045, x / 12.92, ((x + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * x ** (1 / 2.4) - 0.055)


def tileable(img):
    n = img.shape[0]
    t = np.sin(np.linspace(0, np.pi, n)) ** 2
    w = np.outer(t, t)
    w = w[..., None] if img.ndim == 3 else w
    sh = np.roll(np.roll(img, n // 2, 0), n // 2, 1)
    ws = np.roll(np.roll(w, n // 2, 0), n // 2, 1)
    return (img * w + sh * ws) / np.maximum(w + ws, 1e-6)


def cut(path):
    srgb = np.asarray(Image.open(path).convert("RGB").resize((INNER, INNER), Image.LANCZOS), np.float64) / 255.0
    lin = srgb_to_linear(srgb)
    # The plain surface: a wide median (the layer is the minority of pixels), then smoothed.
    small = lin[::4, ::4]
    base = np.stack([ndimage.median_filter(small[..., c], size=31, mode="wrap") for c in range(3)], -1)
    base = ndimage.zoom(base, (INNER / base.shape[0], INNER / base.shape[1], 1), order=1)
    base = ndimage.gaussian_filter(base, (8, 8, 0), mode="wrap")
    # Departure: log-luminance ratio and chroma difference.
    lb = np.maximum(base @ W_LUM, 1e-4)
    li = np.maximum(lin @ W_LUM, 1e-4)
    dl = np.abs(np.log(li / lb))
    ci, cb = lin / li[..., None], base / lb[..., None]
    dc = np.linalg.norm(ci - cb, axis=-1)
    d = ndimage.gaussian_filter(dl + 1.5 * dc, 1.2, mode="wrap")
    lo, hi = np.percentile(d, 55), np.percentile(d, 92)
    a = np.clip((d - lo) / max(hi - lo, 1e-6), 0, 1)
    a = a * a * (3 - 2 * a)
    ratio = lin / np.maximum(base.mean((0, 1)), 1e-4)
    height = np.log(li / lb)
    ratio, a, height = tileable(ratio), tileable(a), tileable(height)
    gy, gx = np.gradient(ndimage.gaussian_filter(height, 1.0, mode="wrap"))
    s = 2.0
    nx, ny = -gx * s * 8, -gy * s * 8
    nz = np.ones_like(nx)
    nn = np.sqrt(nx * nx + ny * ny + nz * nz)
    hn = (height - height.min()) / max(np.ptp(height), 1e-6)
    return ratio, a, nx / nn, ny / nn, hn


def wrap_pad(x):
    return np.pad(x, ((PAD, PAD), (PAD, PAD)) + ((0, 0),) * (x.ndim - 2), mode="wrap")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--raw", default="raw")
    ap.add_argument("--out", default="../../data/art/overlay-kit")
    a = ap.parse_args()
    rec = json.load(open(os.path.join(a.raw, "prompts.json")))
    os.makedirs(a.out, exist_ok=True)
    S = CELL * GRID
    alb = np.zeros((S, S, 4)); nrm = np.zeros((S, S, 4)); nrm[..., :2] = 0.5; nrm[..., 2] = 1.0
    meta = {"cell": CELL, "pad": PAD, "grid": [GRID, GRID], "model": rec["model"], "licence": rec["licence"], "layers": []}
    for L in rec["layers"]:
        p = os.path.join(a.raw, L["name"] + ".png")
        if not os.path.exists(p):
            continue
        i = L["index"]
        ratio, al, nx, ny, h = cut(p)
        y0, x0 = (i // GRID) * CELL, (i % GRID) * CELL
        alb[y0:y0 + CELL, x0:x0 + CELL, :3] = wrap_pad(np.clip(ratio * 0.5, 0, 1))
        alb[y0:y0 + CELL, x0:x0 + CELL, 3] = wrap_pad(al)
        nrm[y0:y0 + CELL, x0:x0 + CELL, 0] = wrap_pad(nx * 0.5 + 0.5)
        nrm[y0:y0 + CELL, x0:x0 + CELL, 1] = wrap_pad(ny * 0.5 + 0.5)
        nrm[y0:y0 + CELL, x0:x0 + CELL, 3] = wrap_pad(h)
        meta["layers"].append({"index": i, "name": L["name"], "coverage": round(float(al.mean()), 3)})
        print(L["name"], "coverage", round(float(al.mean()), 3))
    # RGB stored sRGB-encoded (the game creates textures sRGB, so the sampler returns the linear value); A linear.
    out = np.concatenate([linear_to_srgb(alb[..., :3]), alb[..., 3:]], -1)
    Image.fromarray((out * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(a.out, "overlay-albedo.png"))
    nout = np.concatenate([linear_to_srgb(nrm[..., :3]), nrm[..., 3:]], -1)
    Image.fromarray((nout * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(a.out, "overlay-normal.png"))
    json.dump(meta, open(os.path.join(a.out, "overlay.json"), "w"), indent=2)


if __name__ == "__main__":
    main()
