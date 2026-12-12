"""Turn a 360-degree pose photograph to the direction the game camera looks.

A Panoramax 360 frame's centre is not always the direction of travel, and a pose with
"snap": "road" stands the game camera on the road looking along it. Cutting the photograph at
yaw 0 then compares the game's road with a field beside it (r30-7-gravel, December 2026). This
script cuts the panorama every 5 degrees (pitch and field of view from the pose), keeps the yaw
whose *structure* part (edge directions only, not colour or tone) best matches the game frame,
and writes that cut as the pose photograph and the yaw to <pose>.yaw.

usage: python lab/realism/align-pano.py POSE GAME.png --photos Saved/Realism/photos [--poses lab/realism/poses.json]
"""
import argparse
import importlib.util
import io
import json
import math
import urllib.request
from pathlib import Path

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("score", HERE / "score.py")
score = importlib.util.module_from_spec(spec)
spec.loader.exec_module(score)
HEADERS = {"User-Agent": "OSDS-realism/1.0 (game development; realism score)"}


def fetch(url):
    with urllib.request.urlopen(urllib.request.Request(url, headers=HEADERS), timeout=120) as r:
        return r.read()


def panorama(pid, cache):
    if cache.exists():
        return np.asarray(Image.open(cache).convert("RGB"), dtype=np.float32)
    meta = json.loads(fetch(f"https://api.panoramax.xyz/api/search?ids={pid}"))["features"][0]
    for key in ("sd", "hd", "thumb"):
        if key in meta["assets"]:
            try:
                data = fetch(meta["assets"][key]["href"])
                img = Image.open(io.BytesIO(data)).convert("RGB")
                img.save(cache, quality=92)
                return np.asarray(img, dtype=np.float32)
            except Exception:
                continue
    raise SystemExit(f"no panorama for {pid}")


def cut(src, yaw, pitch, hfov, w, h):
    sh, sw = src.shape[:2]
    f = (w / 2) / math.tan(math.radians(hfov) / 2)
    x = (np.arange(w) - (w - 1) / 2)[None, :].repeat(h, 0)
    y = ((h - 1) / 2 - np.arange(h))[:, None].repeat(w, 1)
    z = np.full((h, w), f)
    p, q = math.radians(pitch), math.radians(yaw)
    y2 = y * math.cos(p) + z * math.sin(p)
    z2 = -y * math.sin(p) + z * math.cos(p)
    x3 = x * math.cos(q) + z2 * math.sin(q)
    z3 = -x * math.sin(q) + z2 * math.cos(q)
    lon = np.arctan2(x3, z3)
    lat = np.arctan2(y2, np.hypot(x3, z3))
    u = np.clip(((lon / (2 * math.pi) + 0.5) * (sw - 1)).round().astype(int), 0, sw - 1)
    v = np.clip(((0.5 - lat / math.pi) * (sh - 1)).round().astype(int), 0, sh - 1)
    return src[v, u]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pose")
    ap.add_argument("game", type=Path)
    ap.add_argument("--photos", type=Path, default=Path("Saved/Realism/photos"))
    ap.add_argument("--poses", type=Path, default=HERE / "poses.json")
    ap.add_argument("--step", type=float, default=5.0)
    a = ap.parse_args(argv)
    pose = next(p for p in json.loads(a.poses.read_text())["poses"] if p["name"] == a.pose)
    view = pose["photo"].get("view")
    if not view:
        raise SystemExit(f"{a.pose} is not a 360 pose")
    src = panorama(pose["photo"]["id"], a.photos / f"{a.pose}-360.jpg")
    aspect = pose["width"] / pose["height"]
    game = score.load(a.game, aspect)
    gh, gw = game.shape[:2]
    best = None
    for yaw in np.arange(-180.0, 180.0, a.step):
        c = cut(src, float(yaw), view["pitch"], view["hfov"], gw, gh) / 255.0
        _, parts, _ = score.score_pair(game, c)
        if best is None or parts["structure"] > best[1]:
            best = (float(yaw), parts["structure"])
    yaw = best[0]
    full = cut(src, yaw, view["pitch"], view["hfov"], pose["width"], pose["height"])
    Image.fromarray(np.clip(full + 0.5, 0, 255).astype(np.uint8)).save(a.photos / f"{a.pose}.jpg", quality=92)
    (a.photos / f"{a.pose}.yaw").write_text(f"{yaw}\n")
    print(f"ALIGN {a.pose}: yaw {yaw:+.0f} (structure {best[1]:.1f})")


if __name__ == "__main__":
    main()
