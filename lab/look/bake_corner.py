"""Bake AI-repainted ground detail for one stretch of road (lab/look/baked-ai-detail.md).

Input: a realism capture of bake poses taken with -OsdsRealismDump (lab/look/bake_poses.py). Per pose:
  realism-<pose>.png / .txt         the frame and its camera (world cm, yaw/pitch/roll, fov, world frame)
  two HighResShot buffer dumps       (1) the frame's BaseColor, SceneDepthWorldUnits, WorldNormal
                                     (2) the id view's BaseColor (surface ids) and CustomStencil (cars, trees)
Steps per view:
  1. surface labels from the id view (data/look/id-map.json); cars and the sky are never touched;
  2. repaint per composite rule (data/look/composite-rules.json) with an open model + depth ControlNet,
     each rule only inside its own label's pixels;
  3. new albedo = the frame's BaseColor x (repaint / frame), so the light in the frame cancels and only
     the added detail is kept (no baked shadows);
  4. each ground pixel's world position from the depth and the camera; splat into a top-down grid in
     zoom-16 tile coordinates, weighted toward near, head-on views.
Output: bake.png (sRGB albedo, alpha = coverage) and bake.json (the grid's tile-coordinate rectangle), which
the game draws as a decal over the ground (-OsdsBake=<dir>).

Run with ComfyUI's embedded Python (torch + CUDA) and OSDS_PYLIB=C:\\aiwork\\look-lane\\pylib (diffusers, OpenEXR):
  python lab/look/bake_corner.py --capture DIR --dumps DIR --first N --out DIR [--month 11] [--texel 0.05]
"""
import argparse
import glob
import json
import math
import os
import re
import sys
import time

if os.environ.get("OSDS_PYLIB"):
    sys.path.insert(0, os.environ["OSDS_PYLIB"])

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(__file__))
from repaint_views import feather, load_pipe  # noqa: E402

HERE = os.path.dirname(__file__)
ROOT = os.path.join(HERE, "..", "..")


def exr(path):
    import OpenEXR
    with OpenEXR.File(path) as f:
        ch = f.channels()
        key = "RGBA" if "RGBA" in ch else ("RGB" if "RGB" in ch else list(ch)[0])
        return np.asarray(ch[key].pixels, np.float32)


def resize(a, w, h, nearest=False):
    """Float image (H,W[,C]) to (h,w)."""
    if a.shape[0] == h and a.shape[1] == w:
        return a
    chans = [a] if a.ndim == 2 else [a[..., i] for i in range(a.shape[2])]
    out = [np.asarray(Image.fromarray(c.astype(np.float32), mode="F").resize((w, h), Image.NEAREST if nearest else Image.BILINEAR)) for c in chans]
    return out[0] if a.ndim == 2 else np.stack(out, -1)


def box_blur(a, r):
    """Mean over a (2r+1)^2 box, edges clamped (summed-area table)."""
    if r <= 0:
        return a
    p = np.pad(a, ((r + 1, r), (r + 1, r), (0, 0)), mode="edge").astype(np.float64)
    c = p.cumsum(0).cumsum(1)
    k = 2 * r + 1
    out = c[k:, k:] - c[:-k, k:] - c[k:, :-k] + c[:-k, :-k]
    return (out / (k * k)).astype(np.float32)


def srgb_to_lin(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def lin_to_srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)


def read_camera(txt):
    t = open(txt, encoding="utf-8").read()
    loc = [float(v) for v in re.search(r"camera world cm X=([-\d.]+) Y=([-\d.]+) Z=([-\d.]+)", t).groups()]
    yaw, pitch, roll = [float(v) for v in re.search(r"camera yaw ([-\d.]+) pitch ([-\d.]+) roll ([-\d.]+)", t).groups()]
    fov = float(re.search(r"horizontal fov ([-\d.]+)", t).group(1))
    m = re.search(r"frame origin tile (-?\d+) (-?\d+) size m ([\d.]+)", t)
    frame = (int(m.group(1)), int(m.group(2)), float(m.group(3)))
    return np.array(loc), yaw, pitch, roll, fov, frame


def rotation(yaw, pitch, roll):
    """Unreal FRotator to the matrix whose columns are the camera's forward (X), right (Y) and up (Z) in world space."""
    cy, sy = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
    cp, sp = math.cos(math.radians(pitch)), math.sin(math.radians(pitch))
    cr, sr = math.cos(math.radians(roll)), math.sin(math.radians(roll))
    fwd = np.array([cp * cy, cp * sy, sp])
    right = np.array([sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp])
    up = np.array([-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp])
    return fwd, right, up


def world_positions(depth_m, loc_cm, yaw, pitch, roll, hfov):
    """World cm of every pixel from the dumped scene depth (metres along the pixel's ray)."""
    h, w = depth_m.shape
    fwd, right, up = rotation(yaw, pitch, roll)
    tx = math.tan(math.radians(hfov) * 0.5)
    xs = ((np.arange(w) + 0.5) / w * 2 - 1) * tx
    ys = (1 - (np.arange(h) + 0.5) / h * 2) * tx * h / w
    X, Y = np.meshgrid(xs, ys)
    # The dumped SceneDepthWorldUnits behaves as the distance along the pixel's ray, not along the view
    # axis: read as view depth, a flat road bent down 0.5 m at the frame's sides (bake030); as ray
    # distance it is flat to 5 cm.
    d = depth_m * 100.0 / np.sqrt(1.0 + X * X + Y * Y)
    return loc_cm[None, None, :] + d[..., None] * (fwd[None, None, :] + X[..., None] * right[None, None, :] + Y[..., None] * up[None, None, :])


def labels(idbase, stencil, depth_m, idmap):
    """Label name per pixel from the id view (nearest id colour), cars and sky marked."""
    h, w = depth_m.shape
    names = list(idmap["base_colour"].keys())
    cols = np.array([idmap["base_colour"][n]["rgb"] for n in names], np.float32)
    d = ((idbase[..., None, :3] - cols[None, None, :, :]) ** 2).sum(-1)
    lab = np.array(names, dtype=object)[d.argmin(-1)]
    lab[d.min(-1) > 0.02] = "other"
    st = np.round(stencil[..., 0]).astype(int) if stencil.ndim == 3 else np.round(stencil).astype(int)
    for n, v in idmap["stencil"].items():
        lab[st == v["value"]] = n
    lab[depth_m >= 60000] = "sky"
    return lab


# Which composite rule repaints which label (the rule's applies.layer/tags, in short).
def rule_for(label, month, rules):
    if label in ("asphalt",):
        return rules.get("track-asphalt-racing-line")
    if label in ("grass", "grass-cured"):
        for r in rules.values():
            if r["id"].startswith("grass-") and month in r["applies"].get("months", []):
                return r
    if label in ("bare-soil", "sand"):
        return rules.get("runoff-gravel-dust")
    if label in ("tree", "foliage"):
        return rules.get("trees-coast-live-oak")
    if label == "far-landscape":
        return rules.get("far-hills-backdrop")
    if label == "barrier":
        return rules.get("barrier-wall-concrete")
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--capture", required=True, help="the realism capture folder (realism-bakeNNN.png/.txt)")
    ap.add_argument("--dumps", required=True, help="the folder with HighresScreenshotNNNNN_*.exr")
    ap.add_argument("--first", type=int, required=True, help="the HighresScreenshot number of the first pose's frame dump")
    ap.add_argument("--out", required=True)
    ap.add_argument("--month", type=int, default=11)
    ap.add_argument("--texel", type=float, default=0.05, help="grid texel, metres")
    ap.add_argument("--size", type=int, default=768)
    ap.add_argument("--steps", type=int, default=16)
    ap.add_argument("--max-depth", type=float, default=45.0, help="metres: farther pixels are too coarse to bake")
    ap.add_argument("--only", type=int, default=0, help="first N views (test)")
    ap.add_argument("--no-repaint", action="store_true", help="project the frame's own albedo (checks the geometry)")
    ap.add_argument("--reuse", default="", help="a folder of earlier NAME.repaint.png to use instead of repainting")
    ap.add_argument("--detail-only", action="store_true", help="carry over the repaint's detail, not its tone (no panels)")
    ap.add_argument("--detail-radius", type=float, default=12.0, help="pixels of the blur that splits detail from tone")
    a = ap.parse_args()

    import torch
    idmap = json.load(open(os.path.join(ROOT, "data", "look", "id-map.json"), encoding="utf-8"))
    rules = {r["id"]: r for r in json.load(open(os.path.join(ROOT, "data", "look", "composite-rules.json"), encoding="utf-8"))["rules"]}
    never = "people, cars, text, letters, numbers, logo, watermark, signature, shadows, lens flare"
    os.makedirs(a.out, exist_ok=True)
    # The realism sidecars (.txt) name the views; the frame is the .png beside it, or the frame dump's own
    # HighresScreenshot png (the shot and the dump fall on the same frame, and the dump's wins).
    views = sorted(p[:-4] + ".png" for p in glob.glob(os.path.join(a.capture, "realism-bake*.txt")))
    if a.only:
        views = views[:a.only]
    t0 = time.time()
    pipe = None if (a.no_repaint or a.reuse) else load_pipe(r"D:\aiwork\look-lane\models\sd15", r"D:\aiwork\look-lane\models\controlnet-depth-sd15")[0]
    acc = None
    log = []
    for vi, vpath in enumerate(views):
        name = os.path.basename(vpath)[len("realism-"):-4]
        n0 = a.first + 2 * vi
        frame_dump = os.path.join(a.dumps, f"HighresScreenshot{n0:05d}")
        id_dump = os.path.join(a.dumps, f"HighresScreenshot{n0 + 1:05d}")
        if not os.path.exists(frame_dump + "_BaseColor.exr") or not os.path.exists(id_dump + "_BaseColor.exr"):
            print(f"{name}: dumps {n0}/{n0 + 1} missing, skipped", flush=True)
            continue
        loc, yaw, pitch, roll, fov, frame = read_camera(vpath[:-4] + ".txt")
        img = Image.open(vpath if os.path.exists(vpath) else frame_dump + ".png").convert("RGB")
        W, H = img.size
        depth = resize(exr(frame_dump + "_SceneDepthWorldUnits.exr")[..., 0], W, H, nearest=True)
        base = resize(exr(frame_dump + "_BaseColor.exr")[..., :3], W, H)
        idbase = resize(exr(id_dump + "_BaseColor.exr")[..., :3], W, H, nearest=True)
        sp = id_dump + "_CustomStencil.exr"
        stencil = resize(exr(sp)[..., 0], W, H, nearest=True) if os.path.exists(sp) else np.zeros((H, W), np.float32)
        lab = labels(idbase, stencil, depth, idmap)
        # Anything the id view did not repaint (cars, trees, the sky's objects) kept its own base colour:
        # it is not a labelled surface, so no rule may touch it (cars are never repainted).
        lab[np.abs(idbase - base).max(-1) < 0.01] = "other"

        # 2. repaint per rule, at the model's size
        s = a.size / max(W, H)
        w8, h8 = int(W * s) // 8 * 8, int(H * s) // 8 * 8
        small = img.resize((w8, h8), Image.LANCZOS)
        rgb = np.asarray(small, np.float32) / 255.0
        out = rgb.copy()
        dd = resize(depth, w8, h8, nearest=True)
        disp = np.where(dd < 60000, np.sqrt(np.clip(np.percentile(dd[dd < 60000], 0.5) / np.maximum(dd, 1e-3), 0, 1)), 0.0)
        control = Image.fromarray((disp * 255).astype(np.uint8)).convert("RGB")
        lab_small = lab[(np.arange(h8) * H // h8)[:, None], (np.arange(w8) * W // w8)[None, :]]
        tv = time.time()
        done = []
        reused = os.path.join(a.reuse, f"{name}.repaint.png") if a.reuse else ""
        if reused and os.path.exists(reused):
            out = np.asarray(Image.open(reused).convert("RGB").resize((w8, h8)), np.float32) / 255.0
            done.append("reused")
        elif pipe is not None:
            by_rule = {}
            for L in set(lab_small.ravel().tolist()):
                r = rule_for(L, a.month, rules)
                if r and r.get("strength", 0) > 0 and idmap["base_colour"].get(L, idmap["stencil"].get(L, {"repaint": False})).get("repaint", False):
                    by_rule.setdefault(r["id"], []).append(L)
            for rid, Ls in by_rule.items():
                m = np.isin(lab_small, Ls)
                if m.mean() < 0.02:
                    continue
                g = torch.Generator("cuda").manual_seed(7 + vi)
                res = pipe(prompt=rules[rid]["prompt"] + ", photograph, natural colours, sharp detail",
                           negative_prompt=never + ", painting, cartoon, oversaturated, blurry" + (", " + rules[rid]["negative"] if rules[rid].get("negative") else ""),
                           image=small, control_image=control, strength=float(rules[rid]["strength"]),
                           num_inference_steps=a.steps, guidance_scale=6.0, controlnet_conditioning_scale=0.8,
                           generator=g).images[0]
                rep = np.asarray(res.resize((w8, h8)), np.float32) / 255.0
                f = feather(m, 1.5)[..., None]
                out = out * (1 - f) + rep * f
                done.append(rid)
        secs = time.time() - tv
        Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8)).save(os.path.join(a.out, f"{name}.repaint.png"))

        # 3. new albedo: base x (repaint / frame) in linear light, at full size
        rep_full = np.asarray(Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8)).resize((W, H), Image.LANCZOS), np.float32) / 255.0
        frm = np.asarray(img, np.float32) / 255.0
        ratio = np.clip((srgb_to_lin(rep_full) + 0.01) / (srgb_to_lin(frm) + 0.01), 0.5, 2.0)
        # Only the repaint's detail carries over, not its tone: each view's repaint shifts the overall
        # tone a little differently, and averaged over 63 views those shifts showed as panels along the
        # track (bake-sd1). The ratio divided by its own blur (about 1 m on the near ground) keeps
        # aggregate, cracks in kerb paint, grass tufts and dust, and leaves the tone to the game.
        if a.detail_only:
            blur = ratio.astype(np.float32)
            for _ in range(3):  # three box blurs make a near-Gaussian
                blur = box_blur(blur, int(a.detail_radius))
            ratio = np.clip(ratio / np.maximum(blur, 1e-3), 0.6, 1.6)
        alb = np.clip(base * ratio, 0, 1)

        # 4. splat ground pixels into the grid (zoom-16 tile coordinates)
        ox, oy, tile_m = frame
        P = world_positions(depth, loc, yaw, pitch, roll, fov)
        ground = np.isin(lab, ["asphalt", "paint", "grass", "grass-cured", "bare-soil", "sand", "paved-ground", "concrete"]) & (depth < a.max_depth)
        tx = ox + P[..., 0] / (tile_m * 100.0)
        ty = oy + P[..., 1] / (tile_m * 100.0)
        if acc is None:
            texel_t = a.texel / tile_m
            acc = {"texel_t": texel_t, "pts": []}
        wgt = 1.0 / np.maximum(depth, 2.0) ** 2   # near views carry more detail
        sel = ground
        acc["pts"].append(np.stack([tx[sel], ty[sel], alb[sel][:, 0], alb[sel][:, 1], alb[sel][:, 2], wgt[sel]], -1).astype(np.float64))
        print(f"{name}: {secs:.0f} s repaint {done}, {sel.sum()} ground px", flush=True)
        log.append({"view": name, "seconds": round(secs, 1), "rules": done, "ground_px": int(sel.sum())})

    pts = np.concatenate(acc["pts"])
    x0, y0 = pts[:, 0].min(), pts[:, 1].min()
    x1, y1 = pts[:, 0].max(), pts[:, 1].max()
    tt = acc["texel_t"]
    gw, gh = int(math.ceil((x1 - x0) / tt)) + 1, int(math.ceil((y1 - y0) / tt)) + 1
    scale = 1.0
    while max(gw, gh) / scale > 4096:
        scale *= 2.0
    tt *= scale
    gw, gh = int(math.ceil((x1 - x0) / tt)) + 1, int(math.ceil((y1 - y0) / tt)) + 1
    ix = ((pts[:, 0] - x0) / tt).astype(int)
    iy = ((pts[:, 1] - y0) / tt).astype(int)
    k = iy * gw + ix
    wsum = np.bincount(k, pts[:, 5], gw * gh)
    col = np.stack([np.bincount(k, pts[:, 2 + c] * pts[:, 5], gw * gh) for c in range(3)], -1) / np.maximum(wsum, 1e-12)[:, None]
    cover = (wsum > 0).reshape(gh, gw)
    col = col.reshape(gh, gw, 3)
    # fill one-texel holes from neighbours (splat gaps), then fade the edge
    from PIL import ImageFilter
    a8 = Image.fromarray((cover * 255).astype(np.uint8))
    for _ in range(2):
        img_c = Image.fromarray((lin_to_srgb(col) * 255).astype(np.uint8))
        filled = np.asarray(img_c.filter(ImageFilter.MaxFilter(3)))
        col = np.where(cover[..., None], col, srgb_to_lin(filled / 255.0))
        a8 = a8.filter(ImageFilter.MaxFilter(3))
        cover = np.asarray(a8) > 0
    alpha = np.asarray(a8.filter(ImageFilter.GaussianBlur(3)), np.float32) / 255.0
    rgba = np.dstack([lin_to_srgb(col), alpha])
    Image.fromarray((rgba * 255).astype(np.uint8), "RGBA").save(os.path.join(a.out, "bake.png"))
    meta = {"version": 1, "tile_rect": [x0, y0, x0 + gw * tt, y0 + gh * tt], "size": [gw, gh],
            "texel_m": tt * frame[2], "frame_origin_tile": [frame[0], frame[1]], "views": len(log),
            "model": "SD 1.5 + ControlNet depth (CreativeML OpenRAIL-M)" if (pipe is not None or a.reuse) else "none (frame albedo)",
            "seconds": round(time.time() - t0, 1),
            "vram_peak_gb": round(torch.cuda.max_memory_allocated() / 1e9, 2) if pipe is not None else 0.0,
            "log": log}
    json.dump(meta, open(os.path.join(a.out, "bake.json"), "w"), indent=1)
    print(f"bake {gw}x{gh} at {tt * frame[2] * 100:.1f} cm, {len(log)} views, {time.time() - t0:.0f} s")


if __name__ == "__main__":
    main()
