"""AI-painted wear: what years of weather and use do to walls, roads and open ground, 4 to 16 m across.

The scans (lab/detail-kit, the Material layer) give a surface its grain up close; this layer gives it the stains, streaks,
patches, tyre paths and worn spots that scan tiles are too small to hold. Painted once, offline, by an open image model over real CC0 photo scans;
the game's own surface shaders mix the result over a surface's own colour, so it stays put and takes the sun and the
headlamps like everything else. No AI runs while driving.

Model: Stable Diffusion XL base 1.0, CreativeML Open RAIL++-M (commercial use allowed under its use restrictions).
Decoder: madebyollin/sdxl-vae-fp16-fix, MIT. The convolutions wrap round the picture's edges, so every tile is seamless.

    python paint.py --out D:/aiwork/surfaces            # paint (torch + diffusers, 8 GB GPU)
    python paint.py --out D:/aiwork/surfaces --sheet    # a contact sheet, each tile shown 2 x 2 to judge the seams
"""
import argparse, os, time

MODEL, VAE = "stabilityai/stable-diffusion-xl-base-1.0", "madebyollin/sdxl-vae-fp16-fix"
FLAT = "flat even overcast light, real photograph, sharp, highly detailed, natural muted colours"
WALL = f"photograph of an exterior wall seen straight on, {FLAT}"
ROAD = f"photograph looking straight down at a road surface, only pavement, {FLAT}"
LAND = f"aerial photograph looking straight down at the ground, {FLAT}"
NEGATIVE = ("window, door, text, letters, graffiti, sign, logo, watermark, person, car, sky, horizon, perspective, frame, border, lane markings, painted lines, "
            "shadow, object, blurry, painting, illustration, 3d render, cartoon, regular pattern, oversaturated")
# name, the photo scan it starts from (Poly Haven, CC0), what, the kind of view, metres a tile covers (estimates).
# From words alone the model painted lane lines, dunes and flat green (2026-12-19): it repaints a real scan instead.
TILES = [
    ("stucco", "plastered_wall_03", "old pale painted stucco, rain streaks running down, faint water stains, patched repairs, hairline cracks", WALL, 6),
    ("concrete", "dirty_concrete", "bare weathered concrete, dark water streaks running down, pale mineral stains, small spalled spots", WALL, 6),
    ("peeling", "concrete_wall_003", "old paint peeling off masonry in patches, chalky and stained, hairline cracks", WALL, 6),
    ("soot", "concrete_floor_damaged_01", "city wall grimy with soot and dust, darker blotches and drips, cleaner washed areas", WALL, 6),
    ("asphalt_old", "aerial_asphalt_01", "old worn asphalt, thin cracks, tyre scuffs, faint oil stains", ROAD, 8),
    ("asphalt_fair", "asphalt_04", "ordinary city asphalt, uneven worn tone, pale dusty patches, scattered fine gravel", ROAD, 8),
    ("asphalt_cracked", "asphalt_02", "weathered asphalt with ragged cracks, crumbling spots", ROAD, 8),
    ("concrete_road", "concrete_floor_damaged_01", "old concrete pavement, dark tyre stains, patched repairs, worn finish", ROAD, 8),
    ("lawn", "grass_ground", "patchy lawn in summer, uneven green, small bare and yellowed spots", LAND, 12),
    ("field", "aerial_grass_rock", "wild meadow, mixed grasses and weeds in uneven clumps, bare earth gaps", LAND, 12),
    ("dry_grass", "park_dirt", "dry rangeland, cured tan grass in clumps with bare pale soil between", LAND, 12),
    ("desert", "aerial_ground_rock", "arid desert ground, fine gravel and sand, small stones, pale and dark patches", LAND, 12),
    ("dirt", "dirt_aerial_03", "compacted bare dirt lot, faint wheel tracks, damp darker areas, dust", LAND, 12),
    ("forest", "aerial_wood_snips", "forest floor, fallen leaves and pine needles, twigs, moss patches and dark soil", LAND, 12),
]
SEED0 = 20261301
STRENGTH = (0.4, 0.6)  # how far a take may leave its scan


def paint(a):
    import torch
    from PIL import Image
    from diffusers import AutoencoderKL, StableDiffusionXLImg2ImgPipeline
    os.makedirs(a.out, exist_ok=True)
    vae = AutoencoderKL.from_pretrained(VAE, torch_dtype=torch.float16)
    pipe = StableDiffusionXLImg2ImgPipeline.from_pretrained(MODEL, vae=vae, torch_dtype=torch.float16, variant="fp16", use_safetensors=True)
    for part in (pipe.unet, pipe.vae):
        for m in part.modules():
            if isinstance(m, torch.nn.Conv2d):
                m.padding_mode = "circular"
    pipe.enable_model_cpu_offload()
    pipe.set_progress_bar_config(disable=True)
    for i, (name, scan, what, view, _) in enumerate(TILES):
        if a.only and name not in a.only.split(","):
            continue
        for take in range(a.takes):
            path = os.path.join(a.out, f"{name}-{take}.png")
            if os.path.exists(path):
                continue
            start = Image.open(os.path.join(a.scans, f"{scan}.jpg")).convert("RGB").resize((1024, 1024), Image.LANCZOS)
            t = time.time()
            g = torch.Generator("cpu").manual_seed(SEED0 + i + 100 * take)
            pipe(f"{what}, {view}", negative_prompt=NEGATIVE, image=start, strength=STRENGTH[take], num_inference_steps=a.steps,
                 guidance_scale=5.5, generator=g).images[0].save(path)
            print(f"{path} {time.time() - t:.0f} s", flush=True)


def sheet(a):
    from PIL import Image
    s = 300
    out = Image.new("RGB", (7 * s, 2 * a.takes * s))
    for i, (name, *_) in enumerate(TILES):
        for take in range(a.takes):
            path = os.path.join(a.out, f"{name}-{take}.png")
            if not os.path.exists(path):
                continue
            t = Image.open(path).convert("RGB").resize((s // 2, s // 2))
            for k in range(4):
                out.paste(t, (i % 7 * s + k % 2 * s // 2, (i // 7 * a.takes + take) * s + k // 2 * s // 2))
    out.save(os.path.join(a.out, "sheet.jpg"), quality=90)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="D:/aiwork/surfaces")
    ap.add_argument("--scans", default="D:/aiwork/surfaces/scans", help="the scans' colour maps, <id>.jpg")
    ap.add_argument("--steps", type=int, default=26)
    ap.add_argument("--takes", type=int, default=2)
    ap.add_argument("--only", default="")
    ap.add_argument("--sheet", action="store_true")
    a = ap.parse_args()
    sheet(a) if a.sheet else paint(a)
