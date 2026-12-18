"""Put each ground scan's own roughness map into the blue channel of detail-normal.png.

Blue was a constant 1 nobody read, so the game gets a shine map for every scan without another
texture or fetch: smooth pebbles, waxy leaves and matte earth answer light differently inside one
material. Numpy and Pillow only. Run it after make_kit.py (which calls it), or alone:

  python scan_shine.py            # writes data/art/detail-kit/detail-normal.png and kit.json

Stored sRGB-encoded like the other channels (the game's sampler decodes it to the linear value),
at 0.97 at most: a blue of 1 is a kit without shine maps and the shader then ignores it.
The generated slices (asphalt, concrete, stucco, brick, bark) have no scan: they keep 1.
"""
import json
import os

import numpy as np
from PIL import Image

# Mean roughness of each dry surface (GGX, 0 mirror .. 1 matte). The scans' own means are not measured and
# disagree wildly (one lawn 0.26, the next 0.54), so only their pattern is kept. Earth and sand from
# data/knowledge/materials.json (soil and sand 0.9-1.0); the rest are estimates: waxy leaves and water-worn
# stones are the smoothest, crushed stone between, and loose fines, litter and crop soil the dullest.
MEAN = {
    "soil": 0.92, "sand": 0.92, "litter": 0.80, "grass": 0.64, "meadow": 0.72, "gravel": 0.80, "scree": 0.76,
    "crop": 0.94, "wetland": 0.58, "cracked": 0.87, "stony_grass": 0.80, "lawn": 0.64, "rock_wall": 0.76,
    "rock_streaked": 0.76, "needles": 0.76, "green_floor": 0.76, "desert_gravel": 0.84, "sandstone": 0.90,
    "river_stones": 0.60, "thin_grass": 0.78, "weeds": 0.66, "grass_on_rock": 0.78, "verge": 0.68,
    "stony_desert": 0.80, "red_soil": 0.92, "lichen_rock": 0.88,
}
CONTRAST = 1.6   # the scans' own spread is small after the shrink to 480 px (estimate)
HOLLOW = 0.16    # dust and fines lie in the hollows: they are rougher than the tops by this much (estimate)
CELL, PAD = 512, 16
INNER = CELL - 2 * PAD
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")


def encode(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * x ** (1 / 2.4) - 0.055)


def tileable(img):
    """The same window blend as make_kit.tileable, so the shine lines up with the colour and the bumps."""
    n = img.shape[0]
    t = np.sin(np.linspace(0, np.pi, n)) ** 2
    w = np.outer(t, t)
    roll = lambda a: np.roll(np.roll(a, n // 2, 0), n // 2, 1)
    return (img * w + roll(img) * roll(w)) / np.maximum(w + roll(w), 1e-6)


def rough_file(cc0, source):
    d = os.path.join(cc0, *source.split("/"))
    return next((os.path.join(d, n) for n in sorted(os.listdir(d)) if "_rough" in n.lower()), None)


def add_shine(kit_dir, cc0):
    nrm_path, json_path = os.path.join(kit_dir, "detail-normal.png"), os.path.join(kit_dir, "kit.json")
    nrm = np.asarray(Image.open(nrm_path).convert("RGBA")).copy()
    alb = np.asarray(Image.open(os.path.join(kit_dir, "detail-albedo.png")).convert("RGBA"))
    kit = json.load(open(json_path))
    for s in kit["slices"]:
        y, x = (s["slice"] // 4) * CELL, (s["slice"] % 4) * CELL
        path = rough_file(cc0, s["source"]) if "/" in s["source"] and "generated" not in s["source"] else None
        if not path:
            nrm[y:y + CELL, x:x + CELL, 2] = 255
            continue
        r = np.asarray(Image.open(path).convert("L").resize((INNER, INNER), Image.LANCZOS), dtype=np.float64) / 255.0
        r = tileable(r)
        h = alb[y + PAD:y + PAD + INNER, x + PAD:x + PAD + INNER, 3] / 255.0  # the slice's height
        h = np.clip((h - h.mean()) / max(h.std(), 1e-3), -2.0, 2.0) / 2.0
        r = np.clip(MEAN[s["name"]] + CONTRAST * (r - r.mean()) - 0.5 * HOLLOW * h, 0.42, 0.97)
        s["rough_mean"], s["rough_p5"], s["rough_p95"] = (round(float(v), 3) for v in (r.mean(), np.percentile(r, 5), np.percentile(r, 95)))
        nrm[y:y + CELL, x:x + CELL, 2] = (encode(np.pad(r, PAD, mode="wrap")) * 255 + 0.5).astype(np.uint8)
    Image.fromarray(nrm, "RGBA").save(nrm_path, optimize=True)
    with open(json_path, "w") as f:
        json.dump(kit, f, indent=2)
    return kit


if __name__ == "__main__":
    for s in add_shine(os.path.join(ROOT, "data", "art", "detail-kit"), os.path.join(ROOT, "data", "art", "cc0"))["slices"]:
        print(s["slice"], s["name"], s.get("rough_mean"), s.get("rough_p5"), s.get("rough_p95"))
