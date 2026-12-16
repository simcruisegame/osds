"""Give the Mini's round centre display and its driver's dial their own sharp textures.

The CARLA model (CC BY 4.0) paints the whole cabin with one 1024 px sheet, so the display was about 80 px across and
read as a smudge from the seat. This moves the two displays' triangles to materials of their own, each with a 1024 px
texture we drew (a plain map, dials and a light ring; no maker's logo or badge). Run once, from the repository root:

    python authoring/cars/mini_screens.py
"""
import json
import math
import random
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

DIR = Path("data/art/traffic/minif56-carla")
SS = 2
N = 1024 * SS


def font(px):
    for f in sorted(Path("data").rglob("*verpass*old*.ttf")) + sorted(Path("data").rglob("*verpass*.ttf")):
        return ImageFont.truetype(str(f), px)
    return ImageFont.load_default(px)


def disc(d, c, r, fill):
    d.ellipse((c[0] - r, c[1] - r, c[0] + r, c[1] + r), fill=fill)


def centre():
    """The round display: satin ring, light ring, black glass, a map across the middle, a status line over it."""
    im = Image.new("RGB", (N, N), (16, 16, 17))
    d = ImageDraw.Draw(im)
    c = (N / 2, N / 2)
    R = N * 0.5
    for i in range(140):  # a brushed satin ring lit from above
        a0 = i * 360 / 140
        v = int(88 + 30 * math.sin(math.radians(a0)) * -1)
        d.pieslice((c[0] - R, c[1] - R, c[0] + R, c[1] + R), a0, a0 + 3.2, fill=(v, v, v + 2))
    disc(d, c, R * 0.885, (10, 10, 11))
    d.arc((c[0] - R * .86, c[1] - R * .86, c[0] + R * .86, c[1] + R * .86), 0, 360, fill=(210, 120, 40), width=int(R * .022))
    disc(d, c, R * 0.82, (9, 10, 12))
    # The map: a band across the glass.
    w, h = int(R * 1.50), int(R * 0.76)
    m = Image.new("RGB", (w, h), (33, 41, 48))
    md = ImageDraw.Draw(m)
    rng = random.Random(7)
    md.polygon([(0, h * .72), (w * .22, h * .66), (w * .4, h * .86), (w * .46, h), (0, h)], fill=(27, 58, 82))
    md.polygon([(w * .68, 0), (w * .93, 0), (w * .88, h * .3), (w * .7, h * .24)], fill=(36, 62, 48))
    for i in range(-6, 16):
        x = i * w / 9 + rng.uniform(-12, 12)
        md.line([(x, 0), (x + h * .42, h)], fill=(70, 80, 90), width=7)
    for i in range(-4, 9):
        y = i * h / 5 + rng.uniform(-8, 8)
        md.line([(0, y), (w, y - w * .16)], fill=(70, 80, 90), width=7)
    road = [(0, h * .30), (w * .25, h * .34), (w * .5, h * .56), (w * .72, h * .52), (w, h * .2)]
    md.line(road, fill=(150, 130, 78), width=26, joint="curve")
    route = [(w * .5, h * .98), (w * .5, h * .56), (w * .72, h * .52), (w, h * .2)]
    md.line(route, fill=(52, 140, 235), width=20, joint="curve")
    cx, cy = w * .5, h * .78
    md.polygon([(cx, cy - 46), (cx + 32, cy + 32), (cx, cy + 14), (cx - 32, cy + 32)], fill=(240, 244, 248))
    mask = Image.new("L", (N, N), 0)
    disc(ImageDraw.Draw(mask), c, R * 0.80, 255)
    band = Image.new("RGB", (N, N))
    band.paste(m, (int(c[0] - w / 2), int(c[1] - h / 2)))
    bm = Image.new("L", (N, N), 0)
    bm.paste(255, (int(c[0] - w / 2), int(c[1] - h / 2), int(c[0] + w / 2), int(c[1] + h / 2)))
    im.paste(band, (0, 0), Image.fromarray(np.minimum(np.array(mask), np.array(bm))))
    d = ImageDraw.Draw(im)
    d.text((c[0], c[1] - R * .50), "72°F", font=font(int(R * .13)), fill=(222, 228, 234), anchor="mm")
    d.text((c[0], c[1] + R * .50), "MAP", font=font(int(R * .10)), fill=(150, 160, 170), anchor="mm")
    for s in (-1, 1):
        d.line([(c[0] + s * R * .34, c[1] + R * .50 - 18), (c[0] + s * (R * .34 + 20), c[1] + R * .50), (c[0] + s * R * .34, c[1] + R * .50 + 18)], fill=(110, 118, 126), width=7)
    return im


def dial():
    """The driver's display, wide and low: speed on the left, engine speed on the right."""
    W, H = N, N * 416 // 1024
    im = Image.new("RGB", (W, H), (8, 8, 9))
    d = ImageDraw.Draw(im)
    R = H * .42
    for cx, top, step, label, red in ((W * .27, 160, 20, "mph", 999), (W * .73, 7, 1, "x1000", 6)):
        c = (cx, H * .52)
        disc(d, c, R, (14, 15, 17))
        d.arc((c[0] - R, c[1] - R, c[0] + R, c[1] + R), 0, 360, fill=(112, 116, 120), width=8)
        n = top // step
        for i in range(n * 4 + 1):
            a = math.radians(135 + 270 * i / (n * 4))
            big = i % 4 == 0
            col = (222, 70, 50) if i / 4 >= red else (230, 234, 238)
            r0, r1 = R * (.78 if big else .86), R * .93
            d.line([(c[0] + math.cos(a) * r0, c[1] + math.sin(a) * r0), (c[0] + math.cos(a) * r1, c[1] + math.sin(a) * r1)], fill=col, width=10 if big else 5)
            if big:
                d.text((c[0] + math.cos(a) * R * .60, c[1] + math.sin(a) * R * .60), str(i // 4 * step), font=font(int(R * .15)), fill=col, anchor="mm")
        d.text((c[0], c[1] + R * .34), label, font=font(int(R * .12)), fill=(140, 148, 156), anchor="mm")
    return im


def main():
    path = DIR / "scene.gltf"
    g = json.loads(path.read_text(encoding="utf-8"))
    names = [m["name"] for m in g["materials"]]
    if "MI_MiniCooper_CentreScreen" in names:
        raise SystemExit("already done")
    types = {5126: np.float32, 5123: np.uint16, 5125: np.uint32}
    counts = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}

    def read(i):
        a = g["accessors"][i]
        v = g["bufferViews"][a["bufferView"]]
        raw = (DIR / g["buffers"][v["buffer"]]["uri"]).read_bytes()
        n = counts[a["type"]]
        return np.frombuffer(raw, types[a["componentType"]], a["count"] * n, v.get("byteOffset", 0) + a.get("byteOffset", 0)).reshape(-1, n)

    blob = bytearray()

    def add(arr, kind, ctype):
        while len(blob) % 4:
            blob.append(0)
        g["bufferViews"].append({"buffer": len(g["buffers"]), "byteOffset": len(blob), "byteLength": arr.nbytes})
        blob.extend(arr.tobytes())
        a = {"bufferView": len(g["bufferViews"]) - 1, "componentType": ctype, "count": len(arr), "type": kind}
        if kind == "VEC3":
            a["min"], a["max"] = [float(x) for x in arr.min(0)], [float(x) for x in arr.max(0)]
        g["accessors"].append(a)
        return len(g["accessors"]) - 1

    mat = names.index("MI_MiniCooper_Details01")
    mesh = next(m for m in g["meshes"] if any(p["material"] == mat for p in m["primitives"]))
    prim = next(p for p in mesh["primitives"] if p["material"] == mat)
    idx = read(prim["indices"]).reshape(-1, 3)
    pos = read(prim["attributes"]["POSITION"])
    corner = pos[idx]
    moved = np.zeros(len(idx), bool)
    # Both faces look back at the seats (-x); up is +y and the driver's right is +z. Metres in the model's frame.
    for name, box, size, draw in (("CentreScreen", CENTRE, (1024, 1024), centre), ("DriverDial", DIAL, (1024, 416), dial)):
        hit = ((corner >= np.array(box[0])) & (corner <= np.array(box[1]))).all((1, 2))
        tri = idx[hit]
        moved |= hit
        used, inv = np.unique(tri, return_inverse=True)
        lo, hi = pos[used].min(0), pos[used].max(0)
        print(name, len(tri), "triangles", lo, hi)
        flat = np.stack([(pos[used][:, 2] - lo[2]) / (hi[2] - lo[2]), (hi[1] - pos[used][:, 1]) / (hi[1] - lo[1])], 1)
        attrs = {k: add(read(v)[used].astype(np.float32), g["accessors"][v]["type"], 5126) for k, v in prim["attributes"].items() if k != "TEXCOORD_0"}
        attrs["TEXCOORD_0"] = add(flat.astype(np.float32), "VEC2", 5126)
        file = f"MI_MiniCooper_{name}_BaseColor.png"
        draw().resize(size, Image.Resampling.LANCZOS).save(DIR / file, optimize=True)
        g["images"].append({"uri": file})
        g["textures"].append({"source": len(g["images"]) - 1, **({"sampler": 0} if g.get("samplers") else {})})
        g["materials"].append({"name": f"MI_MiniCooper_{name}", "pbrMetallicRoughness": {"baseColorTexture": {"index": len(g["textures"]) - 1}, "metallicFactor": 0.0, "roughnessFactor": 0.25}})
        mesh["primitives"].append({"attributes": attrs, "indices": add(inv.reshape(-1, 1).astype(np.uint32), "SCALAR", 5125), "material": len(g["materials"]) - 1, "mode": 4})
    prim["indices"] = add(idx[~moved].reshape(-1, 1).astype(np.uint32), "SCALAR", 5125)
    g["buffers"].append({"uri": "screens.bin", "byteLength": len(blob)})
    (DIR / "screens.bin").write_bytes(bytes(blob))
    path.write_text(json.dumps(g, indent=1), encoding="utf-8")


CENTRE = ((0.440, 0.850, -0.150), (0.4675, 1.150, 0.150))
DIAL = ((0.449, 1.024, -0.364), (0.4588, 1.0925, -0.200))

if __name__ == "__main__":
    main()
