#!/usr/bin/env python3
"""Contact sheets from the pictures render.py wrote: one grid JPG per kind.

Each tile: the render, then the mesh name, triangles, size in m (x by y by height) and the
largest texture; a red note when a material is missing. Sheets are at most --width px wide.

Usage: python scripts/carla-prop-sheets/compose.py --raw C:/aiwork/world-props/sheets/raw --out C:/aiwork/world-props/sheets
"""
import argparse
import json
import math
import os

from PIL import Image, ImageDraw, ImageFont


def font(size, bold=False):
    for name in (["segoeuib.ttf", "arialbd.ttf"] if bold else ["segoeui.ttf", "arial.ttf"]):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            pass
    return ImageFont.load_default()


def tile_text(name, m):
    if m.get("error"):
        return [name, m["error"]], True
    sx, sy, sz = m["size_m"]
    tris = m.get("tris")
    line2 = "%s tris  %.2f x %.2f x %.2f m" % ("{:,}".format(tris) if tris else "?", sx, sy, sz)
    line3 = "tex %d px  %d mat" % (m.get("max_texture", 0), len(m.get("materials", [])))
    if m.get("nanite"):
        line3 += "  nanite"
    bad = bool(m.get("missing_materials"))
    if bad:
        line3 += "  MISSING MAT"
    return [name, line2, line3], bad


def sheet(kind, items, raw, out, width, title_extra=""):
    n = len(items)
    cols = min(n, 6 if n > 12 else 4 if n > 4 else max(n, 1))
    tile = min(512, width // cols)
    text_h = 70
    rows = math.ceil(n / cols)
    head = 56
    img = Image.new("RGB", (cols * tile, head + rows * (tile + text_h)), (24, 24, 24))
    d = ImageDraw.Draw(img)
    d.text((12, 10), "%s  (%d meshes)  CARLA, CC BY 4.0%s" % (kind, n, title_extra), fill=(240, 240, 240), font=font(30, True))
    f1, f2 = font(17, True), font(15)
    for i, (name, m) in enumerate(items):
        x, y = (i % cols) * tile, head + (i // cols) * (tile + text_h)
        p = os.path.join(raw, kind, name + ".png")
        if os.path.exists(p):
            im = Image.open(p).convert("RGB").resize((tile, tile), Image.LANCZOS)
            img.paste(im, (x, y))
        else:
            d.rectangle([x, y, x + tile - 1, y + tile - 1], outline=(200, 60, 60))
            d.text((x + 10, y + 10), "no picture", fill=(220, 80, 80), font=f1)
        lines, bad = tile_text(name, m)
        d.text((x + 6, y + tile + 4), lines[0], fill=(255, 255, 255), font=f1)
        for j, l in enumerate(lines[1:]):
            d.text((x + 6, y + tile + 26 + 20 * j), l, fill=(255, 120, 120) if bad and j == len(lines) - 2 else (200, 200, 200), font=f2)
    path = os.path.join(out, "sheet-%s.jpg" % kind)
    img.save(path, quality=90)
    return path


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--raw", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--width", type=int, default=3000)
    a = ap.parse_args()
    meta = json.load(open(os.path.join(a.raw, "meta.json"), encoding="utf-8"))
    for kind in sorted(meta):
        items = sorted(meta[kind].items())
        # Very large kinds go on more than one sheet.
        per = 48
        for part in range(0, len(items), per):
            chunk = items[part:part + per]
            suffix = "" if len(items) <= per else "  part %d" % (part // per + 1)
            k = kind if len(items) <= per else "%s-%d" % (kind, part // per + 1)
            if k != kind:
                os.makedirs(os.path.join(a.raw, k), exist_ok=True)
                for name, _ in chunk:
                    src = os.path.join(a.raw, kind, name + ".png")
                    dst = os.path.join(a.raw, k, name + ".png")
                    if os.path.exists(src) and not os.path.exists(dst):
                        Image.open(src).save(dst)
            print(sheet(k, chunk, a.raw, a.out, a.width, suffix))


if __name__ == "__main__":
    main()
