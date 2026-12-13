"""Fit the game's camera look to real photographs, offline (docs/research/generative-realism.md).

The game is a generator: its camera (exposure, white balance, contrast, gamma, black level,
saturation) is a set of parameters. This script treats realism.ps1 captures as renders of that
generator, re-applies a candidate camera to them in Python (milliseconds), scores the result
against each pose photograph with score.py, and searches for the camera that gives the best mean
*realness* (score / same-drive real-photo ceiling from calibrate.py) on the training poses. It then
reports the held-out poses, which the fit never saw.

The model works on the final 8-bit frame, so it only approximates what the engine's post-process
does; the fitted values are a starting point that realism.ps1 then checks in the game.

usage:
  python lab/realism/lookfit.py CAPTURES [--photos Saved/Realism/photos] [--calibration Saved/Realism/calibration/calibration.json]
                                [--test pose1,pose2,...] [--iters 400] [--out look-fit.json]
"""
import argparse
import importlib.util
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("score", HERE / "score.py")
score = importlib.util.module_from_spec(spec)
spec.loader.exec_module(score)

# name: (neutral, low, high). Exposure in stops, temperature as a log ratio of red to blue gain,
# tint as green gain, contrast and gamma around 18 % grey, black lift in linear, saturation.
PARAMS = {
    "exposure": (0.0, -1.5, 1.5),
    "temp": (0.0, -0.25, 0.25),
    "tint": (0.0, -0.1, 0.1),
    "contrast": (1.0, 0.6, 1.5),
    "gamma": (1.0, 0.7, 1.4),
    "black": (0.0, -0.01, 0.04),
    "saturation": (1.0, 0.4, 1.6),
}
NAMES = list(PARAMS)


def srgb_to_linear(x):
    return np.where(x <= 0.04045, x / 12.92, ((x + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1 / 2.4) - 0.055)


def apply_camera(rgb8, p):
    """rgb8: HxWx3 float sRGB in 0..1 (score.load). Returns the same."""
    lin = srgb_to_linear(np.asarray(rgb8, dtype=np.float32))
    lin = lin * (2.0 ** p["exposure"])
    gains = np.array([math.exp(p["temp"]), math.exp(p["tint"]), math.exp(-p["temp"])], dtype=np.float32)
    lin = lin * gains
    lum = (lin * np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)).sum(-1, keepdims=True)
    lin = lum + (lin - lum) * p["saturation"]
    lin = np.maximum(lin, 1e-6)
    pivot = 0.18
    lin = pivot * (lin / pivot) ** p["contrast"]
    lin = np.clip(lin, 0, None) ** (1.0 / p["gamma"]) * pivot ** (1 - 1.0 / p["gamma"])
    lin = p["black"] + (1 - p["black"]) * lin
    return linear_to_srgb(lin)


def vec_to_params(v):
    return {n: float(np.clip(v[i], PARAMS[n][1], PARAMS[n][2])) for i, n in enumerate(NAMES)}


def realness(total, ceiling):
    return min(100.0, 100.0 * total / ceiling) if ceiling else None


def evaluate(cases, p):
    out = []
    for c in cases:
        g = apply_camera(c["game"], p)
        total, parts, _ = score.score_pair(g, c["photo"])
        out.append((c["name"], total, realness(total, c["ceiling"]), parts))
    return out


def mean_real(rows):
    rs = [r[2] for r in rows if r[2] is not None]
    return sum(rs) / len(rs) if rs else 0.0


def fit(cases, iters, seed=1):
    """A small (1+lambda) evolution strategy with step-size adaptation (no SciPy needed)."""
    rng = np.random.default_rng(seed)
    lo = np.array([PARAMS[n][1] for n in NAMES])
    hi = np.array([PARAMS[n][2] for n in NAMES])
    best = np.array([PARAMS[n][0] for n in NAMES], dtype=float)
    best_val = mean_real(evaluate(cases, vec_to_params(best)))
    sigma = 0.15
    for _ in range(iters):
        cand = np.clip(best + sigma * (hi - lo) * rng.standard_normal(len(NAMES)), lo, hi)
        val = mean_real(evaluate(cases, vec_to_params(cand)))
        if val > best_val:
            best, best_val = cand, val
            sigma = min(0.3, sigma * 1.3)
        else:
            sigma = max(0.01, sigma * 0.95)
    return vec_to_params(best), best_val


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("captures", type=Path, nargs="+", help="folders with realism-<pose>.png (newest wins)")
    ap.add_argument("--photos", type=Path, default=Path("Saved/Realism/photos"))
    ap.add_argument("--calibration", type=Path, default=Path("Saved/Realism/calibration/calibration.json"))
    ap.add_argument("--poses", type=Path, default=HERE / "poses.json")
    ap.add_argument("--test", default="", help="held-out poses (comma list); default every second pose")
    ap.add_argument("--iters", type=int, default=400)
    ap.add_argument("--out", type=Path, default=Path("Saved/Realism/look-fit.json"))
    a = ap.parse_args(argv)
    poses = {p["name"]: p for p in json.loads(a.poses.read_text())["poses"]}
    calib = json.loads(a.calibration.read_text()) if a.calibration.exists() else {}
    cases = []
    for name, p in poses.items():
        game = next((d / f"realism-{name}.png" for d in reversed(a.captures) if (d / f"realism-{name}.png").exists()), None)
        photo = a.photos / f"{name}.jpg"
        if not game or not photo.exists():
            continue
        same = calib.get(name, {}).get("same", [])
        ceiling = sum(r["total"] for r in same) / len(same) if same else None
        aspect = p["width"] / p["height"]
        g = score.load(game, aspect).astype(np.float32)
        ph = score.load(photo, aspect).astype(np.float32)
        cases.append({"name": name, "game": g, "photo": ph, "ceiling": ceiling})
    if not cases:
        raise SystemExit("no pose has both a capture and a photograph")
    named = [c["name"] for c in cases]
    test = set(a.test.split(",")) if a.test else set(named[1::2])
    train = [c for c in cases if c["name"] not in test and c["ceiling"]]
    held = [c for c in cases if c["name"] in test]
    neutral = vec_to_params([PARAMS[n][0] for n in NAMES])
    print("before (neutral camera):")
    for n, t, r, _ in evaluate(cases, neutral):
        print(f"  {n:18s} raw {t:5.1f}  real {r if r is None else round(r, 1)}  {'test' if n in test else 'train'}")
    p, val = fit(train, a.iters)
    print(f"fitted on {len(train)} training poses (mean realness {val:.1f}):", json.dumps({k: round(v, 3) for k, v in p.items()}))
    rows = evaluate(cases, p)
    for n, t, r, _ in rows:
        print(f"  {n:18s} raw {t:5.1f}  real {r if r is None else round(r, 1)}  {'test' if n in test else 'train'}")
    b_test = mean_real([r for r in evaluate(held, neutral)])
    a_test = mean_real([r for r in rows if r[0] in test])
    print(f"HELD-OUT realness: {b_test:.1f} -> {a_test:.1f} ({len([c for c in held if c['ceiling']])} poses with a ceiling)")
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_text(json.dumps({"params": p, "train": [c["name"] for c in train], "test": sorted(test), "heldout_before": b_test, "heldout_after": a_test}, indent=1))


if __name__ == "__main__":
    main()
