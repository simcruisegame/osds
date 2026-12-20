"""Draws docs/images/guide/where-it-comes-from.jpg: a real game shot with the public source of each thing on it.
   python scripts/docs/draw_sources.py <folder with Overpass fonts>   Sources: CREDITS.md, docs/reference/data-sources.md"""
import os, sys
from PIL import Image, ImageDraw, ImageFont, ImageEnhance
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..')) + '/docs/images/'
F = sys.argv[1]
def font(weight, size): return ImageFont.truetype(f'{F}/Overpass-{weight}.ttf', size)
BIG, SMALL = font('ExtraBold', 36), font('SemiBold', 28)
im = ImageEnhance.Brightness(Image.open(ROOT + 'release-4.2.0/ocean-drive.jpg').convert('RGB')).enhance(.9)
d = ImageDraw.Draw(im)
# heading, source, box corner, the point it names
L = [('Sun and sky', 'this place, this hour, live weather', (560, 40), None),
     ('Buildings', 'outlines: OpenStreetMap, Overture', (40, 130), (200, 330)),
     ('Signals', 'where Overture maps them', (560, 250), (732, 455)),
     ('Trees', 'heights: WRI and Meta. Palms: the climate', (1180, 130), (1285, 320)),
     ('Street and lanes', 'OpenStreetMap', (40, 800), (395, 800)),
     ('Hills and ground', 'height from USGS surveys', (1440, 600), (1600, 580)),
     ('Your car', 'physics, 360 times a second', (1400, 930), (1290, 900))]
for head, src, (x, y), to in L:
    w = int(max(BIG.getlength(head), SMALL.getlength(src))) + 48; h = 104
    if to:
        ex, ey = min(max(to[0], x), x + w), min(max(to[1], y), y + h)
        d.line([(ex, ey), to], fill=(245, 181, 63), width=6)
        d.ellipse([to[0] - 11, to[1] - 11, to[0] + 11, to[1] + 11], fill=(245, 181, 63), outline=(27, 33, 40), width=4)
    d.rounded_rectangle([x, y, x + w, y + h], 14, fill=(27, 33, 40), outline=(245, 181, 63), width=4)
    d.text((x + 24, y + 12), head, font=BIG, fill=(255, 255, 255)); d.text((x + 24, y + 58), src, font=SMALL, fill=(205, 211, 217))
im.resize((1600, 900), Image.LANCZOS).save(ROOT + 'guide/where-it-comes-from.jpg', quality=88)
