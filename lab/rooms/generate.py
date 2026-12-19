"""AI-painted rooms: what a driver sees behind shop, lobby, home and office windows.

Painted once, offline, by an open image model; the game ships one atlas and the wall shader folds each
picture over the room behind a window (interior mapping), so it moves with true parallax and costs two
texture reads. No AI runs while driving.

Model: Stable Diffusion XL base 1.0, CreativeML Open RAIL++-M (commercial use allowed under its use
restrictions). Decoder: madebyollin/sdxl-vae-fp16-fix, MIT.

    python generate.py --out D:/aiwork/rooms            # paint (torch + diffusers, 8 GB GPU)
    python generate.py --out D:/aiwork/rooms --atlas    # pack the picked ones into data/art/rooms
"""
import argparse, json, os, time

MODEL, VAE = "stabilityai/stable-diffusion-xl-base-1.0", "madebyollin/sdxl-vae-fp16-fix"
COMMON = ("symmetrical one-point perspective photograph looking straight into the room from its open front, "
          "back wall, side walls, floor and ceiling all visible, eye level, natural colours, even warm ceiling lights, "
          "real photograph, sharp focus, detailed, empty of people")
NEGATIVE = ("people, person, face, mannequin face, text, letters, lettering, words, logo, brand, sign, watermark, "
            "window frame, glass door, exterior, street, fisheye, tilted, close-up, blurry, painting, illustration, 3d render, cartoon")
# Added from the second take on: the first office came out as a drawing and the first lobby in sepia.
NEGATIVE_MORE = ", drawing, line art, black and white, sepia, monochrome, vintage photograph"
# name, subject. The first twelve are shops and lobbies, the last four homes and offices: the shader picks by range.
ROOMS = [
    ("cafe", "cosy cafe interior with wooden tables and chairs, a counter with an espresso machine at the back, pendant lamps"),
    ("boutique", "small clothes boutique interior with racks of clothes along both side walls and a display table in the middle"),
    ("deco_lobby", "art deco style hotel lobby today, modern colour photograph, pastel pink and turquoise walls, terrazzo floor, reception desk at the back, velvet armchairs and potted palms"),
    ("restaurant", "restaurant dining room with set tables, white tablecloths, banquettes along the walls, dim pendant lights"),
    ("bakery", "bakery shop interior with glass counter full of bread and pastries, shelves of loaves on the back wall"),
    ("grocery", "small corner grocery store interior with full shelves along both walls and a drinks fridge at the back"),
    ("salon", "hair salon interior with styling chairs along the side walls, round mirrors, checkered floor"),
    ("surf_shop", "beach shop interior with colourful swimwear on racks, stacked towels and surfboards on the back wall"),
    ("gallery", "small art gallery interior with abstract paintings on white walls, polished concrete floor, track lights"),
    ("bookshop", "bookshop interior with tall wooden bookshelves on all walls and a table of books"),
    ("bar", "cocktail bar interior with a long bar counter, bottles on lit shelves at the back, bar stools, coloured light"),
    ("hardware", "old hardware store interior with tool walls, wooden drawers, crowded shelves, worn wooden floor"),
    ("living_room", "ordinary home living room with a sofa, a floor lamp, a bookshelf and framed pictures"),
    ("bedroom", "simple hotel room with a bed against the back wall, bedside lamps, curtains at the sides"),
    ("office", "modern small office interior, wooden desks with computer monitors along both walls, black office chairs, grey carpet, bookshelf at the back, ceiling light panels, DSLR photo"),
    ("kitchen", "home kitchen with cabinets on the back wall, a small dining table and a pendant lamp"),
]
SEED0 = 20261219


def paint(a):
    import torch
    from diffusers import AutoencoderKL, StableDiffusionXLPipeline
    os.makedirs(a.out, exist_ok=True)
    vae = AutoencoderKL.from_pretrained(VAE, torch_dtype=torch.float16)
    pipe = StableDiffusionXLPipeline.from_pretrained(MODEL, vae=vae, torch_dtype=torch.float16, variant="fp16", use_safetensors=True)
    pipe.enable_model_cpu_offload()
    for i, (name, subject) in enumerate(ROOMS):
        if a.only and name not in a.only.split(","):
            continue
        for take in range(a.takes):
            path = os.path.join(a.out, f"{name}-{take}.png")
            if os.path.exists(path):
                continue
            t = time.time()
            g = torch.Generator("cpu").manual_seed(SEED0 + i + 100 * take)
            pipe(f"{subject}, {COMMON}", negative_prompt=NEGATIVE + (NEGATIVE_MORE if take else ""), width=1152, height=896, num_inference_steps=a.steps,
                 guidance_scale=6.0, generator=g).images[0].save(path)
            print(f"{path} {time.time() - t:.0f} s", flush=True)


def line_up(im, box, size=512, back=0.45):
    """The picture re-drawn so its back wall (box: left, top, right, bottom as shares of the picture) fills the middle
    `back` of it, as the shader's room has it. Walls, floor and ceiling stretch in depth along their own lines."""
    import cv2
    import numpy as np
    src = np.asarray(im)
    h, w = src.shape[:2]
    x0, y0, x1, y1 = box
    c = (np.arange(size * 2) + 0.5) / (size * 2) * 2 - 1   # -1..1
    u, v = np.meshgrid(c, c)
    m = np.maximum(np.maximum(np.abs(u), np.abs(v)), 1e-6)  # 1 at the open front, `back` at the back wall
    r = 0.5 * ((x1 - x0) + (y1 - y0))
    t = (1 / np.maximum(m, back) - 1) / (1 / back - 1)      # depth, 0 front .. 1 back
    s = (1 / (1 + t * (1 / r - 1)) - r) / (1 - r)           # the same depth in the picture: 1 front .. 0 back
    k = np.maximum(m, back)
    fx, fy = u / k * 0.5 + 0.5, v / k * 0.5 + 0.5           # where on the opening this line ends
    mx = ((x0 + fx * (x1 - x0)) * (1 - s) + fx * s) * w - 0.5
    my = ((y0 + fy * (y1 - y0)) * (1 - s) + fy * s) * h - 0.5
    big = cv2.remap(src, mx.astype(np.float32), my.astype(np.float32), cv2.INTER_CUBIC, borderMode=cv2.BORDER_REPLICATE)
    return cv2.resize(big, (size, size), interpolation=cv2.INTER_AREA)


def atlas(a):
    from PIL import Image
    picks = json.load(open(os.path.join(os.path.dirname(__file__), "picks.json")))
    sheet = Image.new("RGB", (2048, 2048))
    for i, (name, _) in enumerate(ROOMS):
        im = Image.open(os.path.join(a.out, f"{name}-{picks[name]['take']}.png")).convert("RGB")
        sheet.paste(Image.fromarray(line_up(im, picks[name]["back"])), (i % 4 * 512, i // 4 * 512))
    dst = os.path.join(os.path.dirname(__file__), "..", "..", "data", "art", "rooms")
    os.makedirs(dst, exist_ok=True)
    sheet.save(os.path.join(dst, "rooms.png"), optimize=True)
    json.dump({"model": MODEL, "licence": "CreativeML Open RAIL++-M", "decoder": VAE, "steps": a.steps, "guidance": 6.0, "negative": NEGATIVE, "negative_from_take_1": NEGATIVE_MORE,
               "rooms": [{"slice": i, "name": n, "prompt": f"{s}, {COMMON}", "seed": SEED0 + i + 100 * picks[n]["take"], "take": picks[n]["take"], "back_wall": picks[n]["back"]} for i, (n, s) in enumerate(ROOMS)]},
              open(os.path.join(dst, "rooms.json"), "w"), indent=1)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="D:/aiwork/rooms")
    ap.add_argument("--steps", type=int, default=26)
    ap.add_argument("--takes", type=int, default=2)
    ap.add_argument("--only", default="")
    ap.add_argument("--atlas", action="store_true")
    a = ap.parse_args()
    atlas(a) if a.atlas else paint(a)
