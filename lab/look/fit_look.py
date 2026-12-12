"""Fit the per-place colour look (data/look/looks.json) from real photographs.

The look is a small camera grade the engine folds into its tone-mapping LUT, so it costs nothing
per pixel beyond the LUT lookup the frame already does: colour saturation, contrast around mid
grey and a per-channel gain (tint). It is fitted per Köppen climate class (the class decides
light, haze, ground and vegetation colour more than anything else a photo shows), from pairs of a
game capture and a licensed photograph of the same spot (lab/realism: the realism poses).

Only statistics are compared, not pixels, because people, cars, clouds and season never match:
  saturation  ratio of the mean CIELAB chroma (photo / game) over the frame
  contrast    ratio of the L* standard deviation, applied as the engine's contrast exponent
  gain        mean a*, b* offset of the near-neutral pixels (roads, walls, concrete), as RGB gains
Each class takes the median over its poses, then moves only half of the way (SHRINK, an estimate)
toward it and is clamped to a small range, so one odd photograph cannot repaint a whole climate.
The fit runs after the general light fix, from captures of that build.

usage: python lab/look/fit_look.py --captures DIR [--captures DIR ...] --photos DIR --poses lab/realism/poses.json
                                  [--koppen data/climate/koppen-1991-2020.png] [--out data/look/looks.json]
"""
import argparse
import datetime
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "realism"))
import score  # noqa: E402  (load and to_lab)

SHRINK = 0.5  # move half way to the photographs' statistics (estimate: one photo per pose)
LIMITS = {"saturation": (0.85, 1.30), "contrast": (0.90, 1.20), "gain": (0.94, 1.06)}

# Beck et al. (2023) class numbers 1..30, same order as Source/OSDS/Private/Knowledge/OsdsClimate.cpp.
KOPPEN = ["", "Af", "Am", "Aw", "BWh", "BWk", "BSh", "BSk", "Csa", "Csb", "Csc", "Cwa", "Cwb", "Cwc", "Cfa", "Cfb", "Cfc",
          "Dsa", "Dsb", "Dsc", "Dsd", "Dwa", "Dwb", "Dwc", "Dwd", "Dfa", "Dfb", "Dfc", "Dfd", "ET", "EF"]


def koppen_at(grid, lat, lon):
    h, w = grid.shape
    row = int((90.0 - lat) / 180.0 * h)
    col = int((lon + 180.0) / 360.0 * w)
    for r in range(4):  # a sea cell takes the nearest land class within 3 cells
        win = grid[max(row - r, 0):row + r + 1, max(col - r, 0):col + r + 1]
        land = win[win > 0]
        if land.size:
            return KOPPEN[int(np.bincount(land).argmax())]
    return ""


def stats(path, aspect):
    rgb = score.load(path, aspect)
    lab = score.to_lab(rgb).reshape(-1, 3)
    L, a, b = lab[:, 0], lab[:, 1], lab[:, 2]
    chroma = np.hypot(a, b)
    valid = (L > 8) & (L < 97)  # leave out clipped black and white
    neutral = valid & (chroma < 12)
    return {
        "chroma": float(chroma[valid].mean()),
        "lstd": float(L[valid].std()),
        "a": float(a[neutral].mean()) if neutral.sum() > 200 else 0.0,
        "b": float(b[neutral].mean()) if neutral.sum() > 200 else 0.0,
    }


def gains_for_ab(da, db):
    """RGB gains that move a mid-grey by (da, db) in CIELAB (small-offset linearisation at L* 50)."""
    grey = np.full((1, 1, 3), 0.4663)  # sRGB of L* 50
    base = score.to_lab(grey)[0, 0]
    J = np.zeros((2, 3))
    for c in range(3):
        g = grey.copy()
        g[..., c] *= 1.01
        J[:, c] = (score.to_lab(g)[0, 0][1:] - base[1:]) / 0.01
    # Least squares with a fixed mean gain of 1 (exposure stays the camera's job).
    A = np.vstack([J, np.ones((1, 3))])
    t = np.array([da, db, 0.0])
    d, *_ = np.linalg.lstsq(A, t, rcond=None)
    return 1.0 + d


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--captures", action="append", required=True)
    ap.add_argument("--photos", required=True)
    ap.add_argument("--poses", default="lab/realism/poses.json")
    ap.add_argument("--koppen", default="data/climate/koppen-1991-2020.png")
    ap.add_argument("--out", default="data/look/looks.json")
    ap.add_argument("--min-poses", type=int, default=2,
                    help="a class needs this many photographed poses; one photo is its weather and camera, not its climate")
    args = ap.parse_args()

    grid = np.asarray(Image.open(args.koppen))
    poses = json.load(open(args.poses, encoding="utf-8"))["poses"]
    per_class = {}
    rows = []
    for p in poses:
        game = None
        for d in args.captures:
            c = Path(d) / f"realism-{p['name']}.png"
            if c.exists():
                game = c
        photo = Path(args.photos) / f"{p['name']}.jpg"
        if not game or not photo.exists():
            continue
        aspect = p["width"] / p["height"]
        g, f = stats(game, aspect), stats(photo, aspect)
        cls = koppen_at(grid, p["lat"], p["lon"])
        fit = {
            "saturation": f["chroma"] / max(g["chroma"], 1e-3),
            "contrast": f["lstd"] / max(g["lstd"], 1e-3),
            "da": f["a"] - g["a"],
            "db": f["b"] - g["b"],
        }
        rows.append((p["name"], cls, fit))
        per_class.setdefault(cls, []).append(fit)
        print(f"{p['name']:18s} {cls:4s} sat x{fit['saturation']:.2f} contrast x{fit['contrast']:.2f} "
              f"neutral a {fit['da']:+.1f} b {fit['db']:+.1f}")

    def shrink(x, lo, hi):
        return float(np.clip(1.0 + SHRINK * (x - 1.0), lo, hi))

    looks = {}
    for cls, fits in sorted(per_class.items()):
        if len(fits) < args.min_poses:
            print(f"{cls}: {len(fits)} pose(s), below --min-poses {args.min_poses}: left neutral")
            continue
        med = {k: float(np.median([f[k] for f in fits])) for k in fits[0]}
        gain = gains_for_ab(SHRINK * med["da"], SHRINK * med["db"])
        looks[cls] = {
            "saturation": round(shrink(med["saturation"], *LIMITS["saturation"]), 3),
            "contrast": round(shrink(med["contrast"], *LIMITS["contrast"]), 3),
            "gain": [round(float(np.clip(x, *LIMITS["gain"])), 3) for x in gain],
            "poses": sorted(r[0] for r in rows if r[1] == cls),
        }
    # Keep the hand-set "default" look (classes with no fit) from the file being replaced.
    old = Path(args.out)
    if old.exists():
        prev = json.loads(old.read_text(encoding="utf-8")).get("classes", {})
        if "default" in prev:
            looks = {"default": prev["default"], **looks}
    out = {
        "version": 1,
        "note": "Per-climate colour look (lab/look/fit_look.py). Fitted " + datetime.date.today().isoformat()
                + " from the realism poses' licensed photographs (links and licences in lab/realism/poses.json).",
        "shrink": SHRINK,
        "classes": looks,
    }
    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out).write_text(json.dumps(out, indent=1) + "\n", encoding="utf-8")
    print(f"wrote {args.out}: {len(looks)} classes")


if __name__ == "__main__":
    main()
