# Copyright OSDS contributors. All Rights Reserved.
"""The before-and-after picture of the ground photo AI, from a real pair.
python scripts/docs/draw_ai_photo.py <aerial.jpg> <sharpened.jpg> <x> <y> <width px>   (writes docs/images/guide/tech-ai-photo.jpg)"""
import os, sys
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
a, b = Image.open(sys.argv[1]).convert("RGB"), Image.open(sys.argv[2]).convert("RGB")
x, y, w = map(int, sys.argv[3:6])
k, P, G = b.width / a.width, 768, 32
font = lambda n, s: ImageFont.truetype(os.path.join(ROOT, "data", "fonts", "overpass", "Overpass-%s.ttf" % n), s)
im = Image.new("RGB", (P * 2 + G * 3 + 16, P + 250), "#1B2128")
d = ImageDraw.Draw(im)
d.text((G + 20, 34), "AI sharpens the ground, once for each place", font=font("Bold", 50), fill="#F4EFE4")
for i, (src, s, name, note) in enumerate(((a, 1, "The photo from the air", "public, free, a little blurry"), (b, k, "The same photo after the AI", "made on your PC, then saved"))):
    X = G + i * (P + G + 16)
    h = w
    im.paste(src.crop((int(x * s), int(y * s), int((x + w) * s), int((y + h) * s))).resize((P, P), Image.BICUBIC), (X, 116))
    d.text((X + 4, P + 134), name, font=font("Bold", 36), fill="#F5B53F" if i else "#F4EFE4")
    d.text((X + 4, P + 184), note, font=font("Regular", 30), fill="#C6CDD3")
im.save(os.path.join(ROOT, "docs", "images", "guide", "tech-ai-photo.jpg"), quality=88)
