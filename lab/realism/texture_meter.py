"""Texture meter: how much ground detail survives with distance, game frame against a real photo.

The ground below the horizon is cut into horizontal bands (a band higher in the frame is farther
away). In each band the meter measures the detail energy at three scales, the standard deviation of
a difference of Gaussians on log luminance (fine 1-2 px, mid 2-4 px, coarse 4-8 px), so it is blind
to overall brightness and colour and counts only texture. The score per band is game / photo energy:
1.0 matches the photo, under 0.5 reads as smooth ("no texture"), over 2 as noisy.

Usage: python texture_meter.py GAME.png PHOTO.jpg [--horizon 0.45] [--bands 6] [--out report.png]
--horizon is the horizon's height as a share of the frame from the top (both images are resized to
the game frame's size first). Sky and the car (the bottom 15 %) are left out.
"""
import argparse
import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter

SCALES = (("fine", 0.8, 1.6), ("mid", 1.6, 3.2), ("coarse", 3.2, 6.4))


def log_lum(img):
    a = np.asarray(img.convert("RGB")).astype(np.float64) / 255.0
    lin = np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)
    y = lin @ np.array([0.2126, 0.7152, 0.0722])
    return np.log(np.maximum(y, 1e-3))


def band_energy(L, rows):
    out = {}
    for name, s0, s1 in SCALES:
        d = gaussian_filter(L, s0) - gaussian_filter(L, s1)
        out[name] = float(d[rows[0]:rows[1]].std())
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("game"); ap.add_argument("photo")
    ap.add_argument("--horizon", type=float, default=0.45)
    ap.add_argument("--bands", type=int, default=6)
    ap.add_argument("--bottom", type=float, default=0.85)
    a = ap.parse_args()
    g = Image.open(a.game); W, H = g.size
    p = Image.open(a.photo).resize((W, H), Image.LANCZOS)
    Lg, Lp = log_lum(g), log_lum(p)
    top, bot = int(a.horizon * H), int(a.bottom * H)
    # Bands closer together near the horizon, where distance changes fastest.
    edges = [int(top + (bot - top) * (i / a.bands) ** 1.6) for i in range(a.bands + 1)]
    print(f"{'band (far to near)':<20}" + "".join(f"{n:>10}" for n, _, _ in SCALES) + f"{'mean':>10}")
    worst = []
    for i in range(a.bands):
        r = (edges[i], max(edges[i + 1], edges[i] + 2))
        eg, ep = band_energy(Lg, r), band_energy(Lp, r)
        ratios = [eg[n] / max(ep[n], 1e-6) for n, _, _ in SCALES]
        m = float(np.exp(np.mean(np.log(np.maximum(ratios, 1e-6)))))
        worst.append(m)
        print(f"rows {r[0]:>4}-{r[1]:<9}" + "".join(f"{x:>10.2f}" for x in ratios) + f"{m:>10.2f}")
    print(f"TEXTURE overall {float(np.exp(np.mean(np.log(worst)))):.2f} (1.0 = as much detail as the photo)")


if __name__ == "__main__":
    main()
