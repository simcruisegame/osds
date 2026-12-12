#!/usr/bin/env python3
"""The candidate sheet: per street-furniture kind, today's code-built version beside the best
CARLA candidates, each with its marks (US look, logo or text, triangles, texture size, licence).

Reads the pictures and meta.json render.py wrote, and a picks file (JSON):
  {"rows": [{"kind": "hydrant", "title": "Fire hydrant", "ref": "US reference: ...",
             "box": "box_hydrant" | null,
             "candidates": [{"kind": "hydrant", "name": "SM_FireHdrant", "us": "yes",
                             "logo": "none", "note": "..."}]}],
   "fallbacks": {"hydrant": "..."}}
Usage: python candidate.py --raw <raw dir> --picks picks.json --out candidate-sheet.jpg
"""
import argparse
import json
import os

from PIL import Image, ImageDraw, ImageFont


def font(size, bold=False):
    for name in (["segoeuib.ttf", "arialbd.ttf"] if bold else ["segoeui.ttf", "arial.ttf"]):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            pass
    return ImageFont.load_default()


def wrap(d, text, f, width):
    words, lines, cur = text.split(), [], ""
    for w in words:
        t = (cur + " " + w).strip()
        if d.textlength(t, font=f) > width and cur:
            lines.append(cur)
            cur = w
        else:
            cur = t
    if cur:
        lines.append(cur)
    return lines


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--raw", required=True)
    ap.add_argument("--picks", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--tile", type=int, default=470)
    a = ap.parse_args()
    meta = json.load(open(os.path.join(a.raw, "meta.json"), encoding="utf-8"))
    picks = json.load(open(a.picks, encoding="utf-8"))
    T = a.tile
    cols = 1 + max(len(r["candidates"]) for r in picks["rows"])
    text_h, head_h = 150, 64
    fT, fH, fB, fS = font(34, True), font(25, True), font(19, True), font(17)
    rows_h = sum(head_h + T + text_h for _ in picks["rows"])
    img = Image.new("RGB", (cols * T, 70 + rows_h), (22, 22, 22))
    d = ImageDraw.Draw(img)
    d.text((14, 14), "OSDS street props: picks (CARLA and our own) beside today's code-built version",
           fill=(245, 245, 245), font=fT)
    y = 70
    for r in picks["rows"]:
        d.rectangle([0, y, cols * T, y + head_h - 4], fill=(40, 44, 50))
        d.text((12, y + 4), r["title"], fill=(255, 255, 255), font=fH)
        d.text((12, y + 34), r["ref"], fill=(200, 210, 220), font=fS)
        y += head_h
        tiles = [("_box", r["box"], {"us": "-", "logo": "-", "note": "today: code boxes and prisms (approximate rebuild)"})] if r.get("box") else [(None, None, None)]
        tiles += [(c["kind"], c["name"], c) for c in r["candidates"]]
        for i, (kind, name, c) in enumerate(tiles):
            x = i * T
            if name is None:
                d.rectangle([x + 4, y + 4, x + T - 4, y + T - 4], outline=(90, 90, 90))
                d.text((x + 16, y + 16), "no code version today", fill=(180, 180, 180), font=fB)
                continue
            p = os.path.join(a.raw, kind, name + ".png")
            if os.path.exists(p):
                img.paste(Image.open(p).convert("RGB").resize((T, T), Image.LANCZOS), (x, y))
            m = meta.get(kind, {}).get(name, {}) or {k: c[k] for k in ("size_m", "tris", "max_texture") if c and k in c}
            ty = y + T + 4
            label = "TODAY (code)" if kind == "_box" else name
            d.text((x + 8, ty), label, fill=(255, 230, 120) if kind == "_box" else (255, 255, 255), font=fB)
            ty += 24
            if kind != "_box":
                sx, sy, sz = m.get("size_m", [0, 0, 0])
                tris = m.get("tris")
                good = c["us"].startswith("yes")
                d.text((x + 8, ty), "US look: %s   logo/text: %s" % (c["us"], c["logo"]),
                       fill=(140, 230, 140) if good and c["logo"] == "none" else (255, 140, 120), font=fS)
                ty += 21
                d.text((x + 8, ty), "%s tris   %.2f x %.2f x %.2f m   tex %s px" % (
                    "{:,}".format(tris) if tris else "?", sx, sy, sz, m.get("max_texture", "?")), fill=(210, 210, 210), font=fS)
                ty += 21
                d.text((x + 8, ty), "licence: " + c.get("licence", "CC BY 4.0 (CARLA Team)"), fill=(170, 170, 170), font=fS)
                ty += 21
            else:
                sx, sy, sz = m.get("size_m", [0, 0, 0])
                d.text((x + 8, ty), "%.2f x %.2f x %.2f m   %s parts" % (sx, sy, sz, m.get("parts", "?")), fill=(210, 210, 210), font=fS)
                ty += 21
            for line in wrap(d, c.get("note", ""), fS, T - 16)[:3]:
                d.text((x + 8, ty), line, fill=(190, 190, 190), font=fS)
                ty += 20
        y += T + text_h
    img.save(a.out, quality=90)
    print(a.out, img.size)


if __name__ == "__main__":
    main()
