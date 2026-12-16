"""Turn the generated detail photographs into the game's detail kit (CPU only).

Each slice becomes a ratio map with mean 1: the photograph divided by a large blur of
itself, so it only carries fine detail. Absolute colour always comes from the de-lit aerial
photograph or the class colour in the shaders; the kit only modulates it. Each slice is also
made tileable (blended with its half-period shift through a smooth window), so the shader's
hex tiling has no seams. Height (log luminance ratio) gives a normal map by Sobel.

Slices 0-3 and 7 are the generated photographs in --raw; the ground slices 4-6 and 8-30 are CC0
photo scans (Poly Haven, ambientCG; scripts/fetch-cc0.ps1 -Resolution 2k puts them in data/art/cc0),
whose own normal maps are used where the scan has one.

Output (data/art/detail-kit/):
  detail-albedo.png  2048 x 2048, 4 x 4 slices of 512 px (480 px + a 16 px wrapped border),
                     RGB = ratio - 0.5 (ratio clamped to the slice's range, inside 0.5..1.5),
                     A = height 0..1; stored sRGB-encoded (the game creates every texture sRGB,
                     so the sampler returns the linear value).
  detail-normal.png  same layout; RG = tangent-space normal x, y (0.5 = flat),
                     B = the scan's roughness (scan_shine.py; 1 = none), A = 1.
Usage: python make_kit.py --raw <dir with the generated pngs> --out ../../data/art/detail-kit
"""
import argparse
import json
import os

import numpy as np
from PIL import Image
from scipy import ndimage

# name, index, ratio clamp (albedo ranges: a ratio can only move a material inside its real
# range), chroma kept (0 = luminance only), normal strength
# source: a name in --raw, or "provider/id" of a CC0 scan under --cc0.
SLICES = [
    ("asphalt", "asphalt", (0.60, 1.50), 0.3, 2.0),
    ("concrete", "concrete", (0.75, 1.30), 0.3, 1.2),
    ("stucco", "stucco", (0.85, 1.15), 0.2, 0.8),
    ("brick", "brick", (0.60, 1.40), 0.6, 2.0),
    ("soil", "polyhaven/dry_ground_rocks", (0.60, 1.50), 0.5, 2.0),
    ("sand", "polyhaven/coast_sand_01", (0.75, 1.30), 0.3, 1.0),
    ("litter", "polyhaven/forest_leaves_02", (0.50, 1.50), 0.6, 2.5),
    ("bark", "bark", (0.50, 1.50), 0.4, 3.0),
    ("grass", "ambientcg/Grass004", (0.55, 1.50), 0.5, 2.5),
    ("meadow", "polyhaven/leafy_grass", (0.55, 1.50), 0.6, 2.5),
    ("gravel", "polyhaven/gravel_ground_01", (0.60, 1.45), 0.4, 2.5),
    ("scree", "polyhaven/rocks_ground_02", (0.55, 1.50), 0.4, 3.0),
    ("crop", "polyhaven/farm_soil", (0.60, 1.45), 0.4, 2.0),
    ("wetland", "ambientcg/Ground037", (0.55, 1.50), 0.6, 2.0),
    ("cracked", "polyhaven/dry_ground_01", (0.65, 1.35), 0.3, 2.0),
    ("stony_grass", "polyhaven/rocky_terrain_02", (0.55, 1.50), 0.6, 2.5),
    # 16 on (4.0): more than one scan per kind of ground, so a lawn, a wood or a cliff is not one pattern.
    ("lawn", "ambientcg/Grass001", (0.55, 1.50), 0.8, 2.5),
    ("rock_wall", "polyhaven/rock_face_03", (0.50, 1.50), 0.7, 3.0),
    ("rock_streaked", "polyhaven/rock_face", (0.50, 1.50), 0.5, 3.0),
    ("needles", "polyhaven/forrest_ground_03", (0.55, 1.50), 0.7, 2.5),
    ("green_floor", "polyhaven/forrest_ground_01", (0.55, 1.50), 1.0, 2.5),
    ("desert_gravel", "polyhaven/sandy_gravel_02", (0.60, 1.45), 0.6, 2.5),
    ("sandstone", "polyhaven/sandstone_cracks", (0.60, 1.45), 0.6, 3.0),
    ("river_stones", "polyhaven/ganges_river_pebbles", (0.50, 1.50), 0.7, 3.0),
    ("thin_grass", "polyhaven/grass_ground", (0.55, 1.50), 1.0, 2.0),
    ("weeds", "ambientcg/Grass007", (0.55, 1.50), 0.8, 2.5),
    ("grass_on_rock", "polyhaven/aerial_grass_rock", (0.50, 1.50), 1.0, 2.5),
    ("verge", "ambientcg/Grass003", (0.55, 1.50), 0.8, 2.5),
    ("stony_desert", "polyhaven/rocks_ground_05", (0.55, 1.50), 0.5, 3.0),
    ("red_soil", "polyhaven/red_laterite_soil_stones", (0.60, 1.50), 0.6, 2.0),
    ("lichen_rock", "polyhaven/lichen_rock", (0.50, 1.50), 0.7, 3.0),
]
# Scans whose patches (half a metre and up) are the point: a wider blur keeps them.
PATCHY = {"thin_grass", "green_floor", "grass_on_rock", "rock_wall", "rock_streaked", "stony_desert"}
GRID = (4, 8)
CELL, PAD = 512, 16
INNER = CELL - 2 * PAD
W_LUM = np.array([0.2126, 0.7152, 0.0722])


def srgb_to_linear(x):
    return np.where(x <= 0.04045, x / 12.92, ((x + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * x ** (1 / 2.4) - 0.055)


def tileable(img):
    """Blend with the half-period shifted copy through a window that is 0 at the edges."""
    n = img.shape[0]
    t = np.sin(np.linspace(0, np.pi, n)) ** 2
    w = np.outer(t, t)[..., None] if img.ndim == 3 else np.outer(t, t)
    shifted = np.roll(np.roll(img, n // 2, 0), n // 2, 1)
    ws = np.roll(np.roll(w, n // 2, 0), n // 2, 1)
    return (img * w + shifted * ws) / np.maximum(w + ws, 1e-6)


def scan_files(cc0, source):
    """The colour and normal map of a CC0 scan (either site's naming); normal None when absent."""
    d = os.path.join(cc0, *source.split("/"))
    names = sorted(os.listdir(d))
    pick = lambda keys: next((os.path.join(d, n) for n in names if any(k in n.lower() for k in keys)), None)
    return pick(["_color", "_diff_", "_diffuse_", "_col_"]), pick(["normalgl", "_nor_gl_"])


def slice_maps(path, clamp, chroma, strength, normal_path=None, blur_px=INNER / 10):
    rgb = np.asarray(Image.open(path).convert("RGB").resize((INNER, INNER), Image.LANCZOS), dtype=np.float64) / 255.0
    lin = srgb_to_linear(rgb)
    lin = tileable(lin)
    # low frequencies out: divide by a wide blur (wrap: the slice tiles)
    blur = np.stack([ndimage.gaussian_filter(lin[..., c], blur_px, mode="wrap") for c in range(3)], -1)
    ratio = lin / np.maximum(blur, 1e-4)
    lum = ratio @ W_LUM
    tint = ratio / np.maximum(lum[..., None], 1e-4)
    tint = 1.0 + (tint - 1.0) * chroma
    # Soft clamp in log space (tanh toward the slice's range, no flat clipped patches), then
    # back to mean 1; a few rounds, since renormalising moves values toward the limits again.
    lo, hi = np.log(clamp[0]), np.log(clamp[1])
    lum = lum / lum.mean()
    for _ in range(4):
        ln = np.log(np.maximum(lum, 1e-4))
        ln = np.where(ln > 0, hi * np.tanh(ln / hi), lo * np.tanh(ln / lo))
        lum = np.exp(ln)
        lum /= lum.mean()
    ratio = np.clip(lum[..., None] * tint, 0.5, 1.5)
    for _ in range(4):
        ratio = np.clip(ratio / (ratio @ W_LUM).mean(), 0.5, 1.5)
    height = np.log(np.maximum(lum, 1e-3))
    height = ndimage.gaussian_filter(height, 0.8, mode="wrap")
    gx = ndimage.sobel(height, 1, mode="wrap") / 8.0
    gy = ndimage.sobel(height, 0, mode="wrap") / 8.0
    n = np.stack([-gx * strength, -gy * strength, np.ones_like(gx)], -1)
    if normal_path:
        # The scan's own normal map (OpenGL, +Y up) is better than one guessed from colour.
        t = np.asarray(Image.open(normal_path).convert("RGB").resize((INNER, INNER), Image.LANCZOS), dtype=np.float64) / 255.0
        t = tileable(t * 2.0 - 1.0)
        n = np.stack([t[..., 0] * strength / 2.0, -t[..., 1] * strength / 2.0, np.maximum(t[..., 2], 0.2)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    h01 = (height - height.min()) / max(height.max() - height.min(), 1e-6)
    return ratio, n, h01


def pad_wrap(a):
    return np.pad(a, ((PAD, PAD), (PAD, PAD)) + ((0, 0),) * (a.ndim - 2), mode="wrap")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--raw", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--cc0", default=os.path.join(os.path.dirname(__file__), "..", "..", "data", "art", "cc0"))
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    alb = np.zeros((GRID[1] * CELL, GRID[0] * CELL, 4))
    nrm = np.zeros((GRID[1] * CELL, GRID[0] * CELL, 4))
    stats = []
    for i, (name, source, clamp, chroma, strength) in enumerate(SLICES):
        if "/" in source:
            colour, normal = scan_files(a.cc0, source)
            ratio, n, h = slice_maps(colour, clamp, chroma, strength, normal, INNER / (3 if name in PATCHY else 10))
        else:
            ratio, n, h = slice_maps(os.path.join(a.raw, f"{source}.png"), clamp, chroma, strength)
        y, x = (i // 4) * CELL, (i % 4) * CELL
        alb[y:y + CELL, x:x + CELL, :3] = pad_wrap(ratio - 0.5)
        alb[y:y + CELL, x:x + CELL, 3] = pad_wrap(h)
        nrm[y:y + CELL, x:x + CELL, :2] = pad_wrap(n[..., :2] * 0.5 + 0.5)
        nrm[y:y + CELL, x:x + CELL, 2:] = 1.0
        lum = ratio @ W_LUM
        stats.append({"slice": i, "name": name, "source": source if "/" in source else "generated (raw/" + source + ".png)", "ratio_mean": round(float(lum.mean()), 4),
                      "ratio_p5": round(float(np.percentile(lum, 5)), 3), "ratio_p95": round(float(np.percentile(lum, 95)), 3)})
    # sRGB-encode RGB and A alike: the game makes the texture sRGB and its sampler decodes RGB only,
    # so A is stored linear.
    a8 = np.concatenate([linear_to_srgb(alb[..., :3]), alb[..., 3:]], -1)
    n8 = np.concatenate([linear_to_srgb(nrm[..., :3]), nrm[..., 3:]], -1)
    Image.fromarray((a8 * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(a.out, "detail-albedo.png"), optimize=True)
    Image.fromarray((n8 * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(a.out, "detail-normal.png"), optimize=True)
    with open(os.path.join(a.out, "kit.json"), "w") as f:
        json.dump({"cell": CELL, "pad": PAD, "grid": list(GRID), "slices": stats}, f, indent=2)
    print(json.dumps(stats, indent=1))
    from scan_shine import add_shine
    add_shine(a.out, a.cc0)


if __name__ == "__main__":
    main()
