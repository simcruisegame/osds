"""Builds data/art/plants/grass-cards.png from the cells render_cells.py made (python make_cards.py <cells folder> <out.png>).
4 x 4 cells of 512 px: rows field, cured, bunch, weeds; four versions each; the foot of the plants at a cell's bottom.
RGB: albedo over its row's mean (its hue partly evened out), over 4 (sRGB encoded), so the game's own place and season colour stays the mean.
Alpha: coverage. Empty pixels hold colour spread from the plants, so smaller mips do not darken the edges."""
import glob, os, sys
import numpy as np
from PIL import Image

N = 512
LUM = np.array([0.2126, 0.7152, 0.0722], np.float32)
CHROMA = (0.45, 0.6, 0.6, 0.8)                             # weeds keep more, for their flowers
lin = lambda c: np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
srgb = lambda c: np.where(c <= 0.0031308, c * 12.92, 1.055 * np.maximum(c, 1e-9) ** (1 / 2.4) - 0.055)
src, out = sys.argv[1:3]
sheet = np.zeros((4 * N, 4 * N, 4), np.float32)
for r in range(4):
    cells = []
    for v in range(4):
        a = np.asarray(Image.open(glob.glob(os.path.join(src, f"{r}-{v}-*.png"))[0]).convert("RGBA"), np.float32) / 255
        pre = np.dstack([lin(a[..., :3]) * a[..., 3:], a[..., 3]])
        small = np.dstack([np.asarray(Image.fromarray(pre[..., c]).resize((N, N), Image.BOX)) for c in range(4)])
        small[:, :6] = 0; small[:, -6:] = 0; small[:6] = 0     # nothing at the cell's edge: no bleeding into the next
        cells.append(small)
    total = sum(c[..., :3].sum((0, 1)) for c in cells) / sum(c[..., 3].sum() for c in cells)
    print(r, "mean albedo", total.round(3), "cover", [round(float((c[..., 3] > .5).mean()), 2) for c in cells])
    for v, c in enumerate(cells):
        fill, w = c[..., :3].copy(), c[..., 3:].copy()
        for radius in (2, 4, 8, 16, 32, 64, 128):              # spread colour outward, finest first
            k = N // radius
            lo = np.dstack([np.asarray(Image.fromarray(x).resize((k, k), Image.BOX).resize((N, N), Image.BILINEAR)) for x in (*c[..., :3].transpose(2, 0, 1), c[..., 3])])
            need = np.clip(1 - w * 50, 0, 1); fill += need * lo[..., :3]; w += need * lo[..., 3:]
        rgb = np.where(w > 1e-5, fill / np.maximum(w, 1e-5), total)
        ratio = rgb / total
        light = (rgb @ LUM / (total @ LUM))[..., None]         # the game's colour carries the hue: keep half the plants' own
        ratio = light + CHROMA[r] * (ratio - light)
        dark = (ratio @ LUM)[..., None]                        # thin tips come out near black in the render: no real blade is
        ratio = ratio + np.maximum(0.45 - dark, 0)
        sheet[r * N:(r + 1) * N, v * N:(v + 1) * N] = np.dstack([srgb(np.clip(ratio / 4, 0, 1)), c[..., 3]])
os.makedirs(os.path.dirname(out), exist_ok=True)
Image.fromarray((np.clip(sheet, 0, 1) * 255 + .5).astype(np.uint8)).save(out, optimize=True)
print(os.path.getsize(out) // 1024, "KB")
