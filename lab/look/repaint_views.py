"""Repaint game views with an open image model, per composite rule (offline, prototype).

For each view (a game frame plus its scene depth, and its base colour if dumped), this
runs img2img with a depth ControlNet, once per composite rule that has pixels in the view,
and pastes each result back inside that rule's mask (feathered). Pixels that no rule
covers, and the sky, stay as rendered. The model is a path: SD 1.5 now, SDXL later
(the SDXL pipeline classes are picked when the model folder says so).

Only open, commercial-use models (CreativeML OpenRAIL-M / OpenRAIL++). No Higgsfield
output, no non-commercial weights. See lab/look/baked-ai-detail.md.

Usage (ComfyUI's embedded Python has torch + CUDA; diffusers sits in a side folder):
  set PYTHONPATH=C:\\aiwork\\look-lane\\pylib
  python lab/look/repaint_views.py --views DIR --out DIR [--model DIR --controlnet DIR]
      [--rules data/look/composite-rules.json] [--size 768] [--steps 20] [--seed 7]

A view is <name>.png with <name>.depth.exr (Unreal's SceneDepth dump) or <name>.depth.png (bright = near, as the ControlNet expects;
--depth-far-is-bright flips it) and optionally <name>.basecolor.png.
"""
import argparse
import json
import os
import sys
import time

# ComfyUI's embedded Python ignores PYTHONPATH; diffusers sits in a side folder.
if os.environ.get("OSDS_PYLIB"):
    sys.path.insert(0, os.environ["OSDS_PYLIB"])

import numpy as np
from PIL import Image, ImageFilter


def depth_from_exr(path, sky=60000.0):
    """Unreal's SceneDepthWorldUnits dump (half float; the sky saturates at 65504) to the ControlNet's 0..1 near-bright disparity."""
    import OpenEXR
    with OpenEXR.File(path) as f:
        ch = f.channels()
        key = "R" if "R" in ch else ("RGBA" if "RGBA" in ch else ("RGB" if "RGB" in ch else list(ch)[0]))
        px = np.asarray(ch[key].pixels, np.float32)
    d = px[..., 0] if px.ndim == 3 else px
    d = np.maximum(d, 1.0)
    disp = 1.0 / d
    near = np.percentile(disp[d < sky], 99.5) if (d < sky).any() else disp.max()
    out = np.clip(disp / near, 0.0, 1.0) ** 0.5   # sqrt spreads the far field, as MiDaS maps look
    out[d >= sky] = 0.0
    return out

# Masks for the rules in composite-rules.json, from what a frame carries without a
# per-object id buffer yet: depth (sky, far terrain) and base colour (paint, grass,
# asphalt). The real id map (custom stencil per tile layer) replaces this later.
def rule_masks(rgb, base, depth01, sky_depth=0.02, far_depth=0.065):
    """rgb, base: float HxWx3 in 0..1; depth01: HxW, 1 = near, 0 = far/sky."""
    src = base if base is not None else rgb
    r, g, b = src[..., 0], src[..., 1], src[..., 2]
    mx, mn = src.max(-1), src.min(-1)
    sat = (mx - mn) / np.maximum(mx, 1e-4)
    sky = depth01 <= sky_depth
    far = (~sky) & (depth01 < far_depth)
    near = ~(sky | far)
    green = (g > r * 1.05) & (g > b * 1.05) & (sat > 0.15)
    straw = (r > b * 1.25) & (g > b * 1.1) & (sat > 0.18) & (sat < 0.6) & ~green
    red = (r > g * 1.6) & (r > b * 1.6) & (sat > 0.45)
    white = (mn > 0.62) & (sat < 0.12)
    grey = (sat < 0.12) & (mx < 0.45)
    masks = {
        "sky": sky,
        "far-hills-backdrop": far,
        "kerb-red-white": near & (red | white),
        "grass-coastal-california-dry": near & (straw | green) & ~red,
        "track-asphalt-racing-line": near & grey & ~white,
        "trees-coast-live-oak": near & green & (depth01 < 0.5) & (mx < 0.35),
    }
    masks["grass-coastal-california-dry"] &= ~masks["trees-coast-live-oak"]
    return masks


def feather(mask, px):
    im = Image.fromarray((mask * 255).astype(np.uint8))
    if px > 0:
        im = im.filter(ImageFilter.MaxFilter(3)).filter(ImageFilter.GaussianBlur(px))
    return np.asarray(im, np.float32) / 255.0


def load_pipe(model, controlnet):
    import torch
    from diffusers import ControlNetModel
    sdxl = os.path.exists(os.path.join(model, "text_encoder_2"))
    if sdxl:
        from diffusers import StableDiffusionXLControlNetImg2ImgPipeline as P
    else:
        from diffusers import StableDiffusionControlNetImg2ImgPipeline as P
    cn = ControlNetModel.from_pretrained(controlnet, torch_dtype=torch.float16, variant="fp16")
    kw = {} if sdxl else {"safety_checker": None, "requires_safety_checker": False}
    pipe = P.from_pretrained(model, controlnet=cn, torch_dtype=torch.float16, variant="fp16", **kw)
    pipe.to("cuda")
    pipe.enable_attention_slicing()
    pipe.set_progress_bar_config(disable=True)
    return pipe, sdxl


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--views", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--model", default=r"C:\aiwork\look-lane\models\sd15")
    ap.add_argument("--controlnet", default=r"C:\aiwork\look-lane\models\controlnet-depth-sd15")
    ap.add_argument("--rules", default=os.path.join(os.path.dirname(__file__), "..", "..", "data", "look", "composite-rules.json"))
    ap.add_argument("--size", type=int, default=768, help="long side of the repaint")
    ap.add_argument("--steps", type=int, default=20)
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--depth-far-is-bright", action="store_true")
    ap.add_argument("--only", default="", help="comma list of view names")
    a = ap.parse_args()

    import torch
    rules = {r["id"]: r for r in json.load(open(a.rules, encoding="utf-8"))["rules"]}
    never = "people, cars, text, letters, numbers, logo, watermark, signature, shadows, lens flare"
    os.makedirs(a.out, exist_ok=True)
    t0 = time.time()
    pipe, sdxl = load_pipe(a.model, a.controlnet)
    print(f"model loaded in {time.time() - t0:.0f} s (sdxl={sdxl})", flush=True)

    names = sorted(f[:-4] for f in os.listdir(a.views)
                   if f.endswith(".png") and f.count(".") == 1)
    if a.only:
        names = [n for n in names if n in a.only.split(",")]
    log = []
    for name in names:
        src = Image.open(os.path.join(a.views, name + ".png")).convert("RGB")
        W, H = src.size
        s = a.size / max(W, H)
        w8, h8 = int(W * s) // 8 * 8, int(H * s) // 8 * 8
        img = src.resize((w8, h8), Image.LANCZOS)
        epath = os.path.join(a.views, name + ".depth.exr")
        if os.path.exists(epath):
            depth = Image.fromarray((depth_from_exr(epath) * 255).astype(np.uint8)).resize((w8, h8), Image.BILINEAR)
        else:
            depth = Image.open(os.path.join(a.views, name + ".depth.png")).convert("L").resize((w8, h8), Image.BILINEAR)
        depth.save(os.path.join(a.out, name + ".control.png"))
        d01 = np.asarray(depth, np.float32) / 255.0
        if a.depth_far_is_bright:
            d01 = 1.0 - d01
            depth = Image.fromarray((d01 * 255).astype(np.uint8))
        bpath = os.path.join(a.views, name + ".basecolor.png")
        base = (np.asarray(Image.open(bpath).convert("RGB").resize((w8, h8), Image.BILINEAR), np.float32) / 255.0
                if os.path.exists(bpath) else None)
        rgb = np.asarray(img, np.float32) / 255.0
        masks = rule_masks(rgb, base, d01)
        control = depth.convert("RGB")
        out = rgb.copy()
        cover = np.zeros(d01.shape, np.float32)
        tv = time.time()
        for rid, m in masks.items():
            rule = rules.get(rid)
            frac = float(m.mean())
            if rule is None or rule.get("strength", 0) <= 0 or frac < 0.01:
                continue
            g = torch.Generator("cuda").manual_seed(a.seed)
            res = pipe(prompt=rule["prompt"] + ", photograph, natural colours, sharp detail",
                       negative_prompt=never + ", painting, cartoon, oversaturated, blurry",
                       image=img, control_image=control, strength=float(rule["strength"]),
                       num_inference_steps=a.steps, guidance_scale=6.0,
                       controlnet_conditioning_scale=0.8, generator=g).images[0]
            rep = np.asarray(res.resize((w8, h8)), np.float32) / 255.0
            f = feather(m, 2.0)[..., None]
            out = out * (1 - f) + rep * f
            cover = np.maximum(cover, f[..., 0])
            res.save(os.path.join(a.out, f"{name}.{rid}.full.png"))
            log.append({"view": name, "rule": rid, "pixels": round(frac, 3)})
        secs = time.time() - tv
        final = Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8)).resize((W, H), Image.LANCZOS)
        final.save(os.path.join(a.out, name + ".repaint.png"))
        # The mask overview: which rule owns which pixel (for the seam and smear check).
        pal = {"sky": (90, 140, 220), "far-hills-backdrop": (160, 120, 200), "kerb-red-white": (230, 40, 40),
               "grass-coastal-california-dry": (200, 180, 60), "track-asphalt-racing-line": (90, 90, 90),
               "trees-coast-live-oak": (30, 120, 40)}
        ov = np.zeros((h8, w8, 3), np.uint8)
        for rid, m in masks.items():
            ov[m] = pal[rid]
        Image.fromarray(ov).save(os.path.join(a.out, name + ".masks.png"))
        side = Image.new("RGB", (W * 2, H))
        side.paste(src, (0, 0)); side.paste(final, (W, 0))
        side.save(os.path.join(a.out, name + ".side.png"))
        print(f"{name}: {secs:.1f} s, repainted {cover.mean() * 100:.0f} % of pixels", flush=True)
        log.append({"view": name, "seconds": round(secs, 1), "covered": round(float(cover.mean()), 3)})
    json.dump({"model": a.model, "controlnet": a.controlnet, "size": a.size, "steps": a.steps,
               "total_s": round(time.time() - t0, 1),
               "vram_peak_gb": round(torch.cuda.max_memory_allocated() / 1e9, 2), "log": log},
              open(os.path.join(a.out, "repaint.json"), "w"), indent=1)
    print(f"done in {time.time() - t0:.0f} s, VRAM peak {torch.cuda.max_memory_allocated() / 1e9:.2f} GB")


if __name__ == "__main__":
    sys.exit(main())
