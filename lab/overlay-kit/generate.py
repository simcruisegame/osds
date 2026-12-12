"""Generate the overlay kit's source photographs once, offline (Test 5, lab/look/tile-projector.md).

The overlay kit is a library of see-through layers (cracks, tar patches, stains, sand drifts, litter,
weed tufts) that the ground and path shaders lay over their own surface where the ground recipe says.
This script makes the source photographs; make_overlays.py cuts the layers out (alpha from the
departure from the plain surface) and packs the atlas.

Model: Stable Diffusion XL base 1.0, CreativeML Open RAIL++-M (commercial use allowed under its use
restrictions); the copy already in this PC's Hugging Face cache (offline, no download).
Usage: python generate.py --out raw   (an environment with torch + diffusers)
"""
import argparse, json, os, sys
if os.environ.get("OSDS_PYLIB"):
    sys.path.insert(0, os.environ["OSDS_PYLIB"])
os.environ.setdefault("HF_HUB_OFFLINE", "1")
import torch
from diffusers import StableDiffusionXLPipeline

MODEL = "stabilityai/stable-diffusion-xl-base-1.0"
COMMON = ("top-down orthographic photograph straight down, seamless texture, soft daylight, "
          "no strong shadows, no perspective, evenly lit, high detail, sharp focus, 2 metres across")
NEGATIVE = ("shadow, vignette, perspective, horizon, sky, person, text, watermark, logo, brand, label, "
            "border, frame, blurry, painting, illustration, 3d render, cartoon")
LAYERS = [
    # paving: roads, paths, pavements, car parks (any climate)
    ("cracks", "plain light grey concrete pavement with long branching cracks and a few chipped crumbling holes"),
    ("tar", "plain light grey concrete pavement with black tar crack sealing lines and dark asphalt repair patches"),
    ("stains", "plain light grey concrete pavement with dark oil stains, water marks and rust drips"),
    ("dirt", "plain light grey concrete pavement with dark dirt and grime in patches and along one edge"),
    ("tyre", "plain grey asphalt road with dark rubber tyre marks and polished wheel tracks"),
    # windblown or fallen cover on any surface (climate picks which)
    ("sand", "plain light grey concrete pavement with thin drifts of windblown pale beach sand along it"),
    ("leaves", "plain grey asphalt with scattered fallen brown and yellow tree leaves and small twigs"),
    ("fronds", "plain pale sandy soil with scattered dry palm frond pieces, coconut husk fibres and small twigs"),
    ("pebbles", "plain pale sandy soil with scattered small stones, pebbles and broken shells"),
    ("gravel", "plain brown dirt road shoulder with loose grey gravel, small rocks and tyre ruts"),
    # natural ground: verges, scrub, prairie, rock
    ("tufts", "plain pale sandy soil with sparse small tufts of coarse green grass and tiny weeds"),
    ("dryweeds", "plain brown soil with sparse tufts of dry golden grass and small dry weeds"),
    ("scrub", "plain dry brown soil with low grey-green coastal scrub bushes, sage and small rocks"),
    ("lichen", "plain grey granite rock surface with orange and pale green lichen patches and fine cracks"),
    # walls and roofs
    ("streaks", "plain white painted stucco wall with dark rain streaks running down and green algae near the base"),
    ("roofdirt", "plain light grey flat roof membrane with dark dirt, puddle marks and moss in patches"),
]
SEED0 = 20261206


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="raw")
    ap.add_argument("--steps", type=int, default=30)
    ap.add_argument("--guidance", type=float, default=6.0)
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    pipe = StableDiffusionXLPipeline.from_pretrained(MODEL, torch_dtype=torch.float16, variant="fp16", use_safetensors=True)
    pipe.enable_model_cpu_offload()
    pipe.vae.enable_tiling()
    record = {"model": MODEL, "licence": "CreativeML Open RAIL++-M", "steps": a.steps, "guidance": a.guidance,
              "size": 1024, "negative": NEGATIVE,
              "layers": [{"index": i, "name": n, "prompt": f"{s}, {COMMON}", "seed": SEED0 + i} for i, (n, s) in enumerate(LAYERS)]}
    for i, (name, subject) in enumerate(LAYERS):
        if a.only and name not in a.only.split(","):
            continue
        g = torch.Generator("cpu").manual_seed(SEED0 + i)
        img = pipe(f"{subject}, {COMMON}", negative_prompt=NEGATIVE, num_inference_steps=a.steps,
                   guidance_scale=a.guidance, width=1024, height=1024, generator=g).images[0]
        img.save(os.path.join(a.out, f"{name}.png"))
        print("made", name, flush=True)
    with open(os.path.join(a.out, "prompts.json"), "w") as f:
        json.dump(record, f, indent=2)


if __name__ == "__main__":
    main()
