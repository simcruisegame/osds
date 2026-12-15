"""Paints maker logos and lettering out of the traffic car textures (#211). Size, mode and format stay.

A mark on a plain part becomes one flat colour; a mark on a shaded part is filled smoothly from the
pixels round it (Laplace). Run it once after a model is fetched again, then look at the textures:
    python scripts/osds-cars/paint_out_marks.py [text in the texture's path]
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, JpegImagePlugin

ART = Path(__file__).resolve().parents[2] / 'data' / 'art' / 'traffic'


def box(x0, y0, x1, y1):
    return [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]


def disc(x, y, r):
    return [(x + r * np.cos(a), y + r * np.sin(a)) for a in np.linspace(0, 2 * np.pi, 24, endpoint=False)]


HORSE = [(3728, 722), (3762, 706), (3812, 706), (3838, 735), (3842, 784), (3828, 792), (3800, 790), (3745, 770), (3728, 748)]
MINI = 'minif56-carla/MI_MiniCooper_'
# texture: list of (polygon or None for the whole picture, colour or None for the smooth fill)
MARKS = {
    'camaro85-c6d20cc3/textures/CHEVY_LOGO_baseColor.png': [(None, 0)],
    'camaro85-c6d20cc3/textures/IROCZ_baseColor.png': [(None, (0, 0))],
    'camaro85-c6d20cc3/textures/Material_baseColor.jpeg': [(box(22, 24, 103, 76), (45, 45, 45))],
    'crv25-91c66738/textures/license_baseColor.jpeg': [(None, (0, 0, 0))],
    # Wheel centre emblem and spare badge letters: the grey of the car's black plastic.
    'crv25-91c66738/textures/Material.005_baseColor.png': [(None, (48, 46, 46))],
    'odyssey-175ce6fb/textures/ban_Material_baseColor.jpeg': [
        (disc(128, 131, 15), (14, 14, 14)), (disc(381, 127, 15.5), None), (disc(379, 380.5, 12), (190, 190, 192))],
    'odyssey-175ce6fb/textures/kaca_Material_baseColor.jpeg': [(box(14, 198, 98, 266), (0, 0, 0))],
    'odyssey-175ce6fb/textures/lamp_Material_baseColor.jpeg': [
        (box(26, 700, 178, 832), (120, 120, 122)), (box(184, 762, 570, 846), (120, 120, 122)),
        (box(868, 120, 915, 430), None)],
    'accord18-54c22744/textures/material_0_baseColor.png': [
        (box(668, 884, 728, 952), None), ([(728, 1160), (746, 1160), (756, 1282), (736, 1282)], None)],
    'mustang65-05f2a294/textures/surfaceShader9SG_baseColor.jpeg': [(HORSE, None)],
    'mustang65-05f2a294/textures/surfaceShader9SG_metallicRoughness.png': [(HORSE, None)],
    MINI + 'Details01_BaseColor.png': [(box(743, 108, 775, 130), None), (box(492, 666, 552, 694), (0, 0, 0))],
    MINI + 'Details02_BaseColor.png': [(box(609, 124, 655, 146), (195, 199, 200))],
    MINI + 'Details02_MetallicRoughness.png': [
        (box(609, 124, 655, 146), (0, 8, 244)), (box(783, 845, 852, 875), None), (box(15, 960, 97, 986), (0, 48, 236))],
    MINI + 'Details02_Normal.png': [
        (box(1568, 1692, 1704, 1752), (128, 128, 255)), (box(500, 1448, 722, 1542), (128, 128, 255)),
        (box(506, 1580, 738, 1674), (128, 128, 255))],
}


def smooth(a, mask):
    ys, xs = np.nonzero(mask)
    y0, y1, x0, x1 = ys.min() - 1, ys.max() + 2, xs.min() - 1, xs.max() + 2
    m = mask[y0:y1, x0:x1]
    p = a[y0:y1, x0:x1].astype(float)
    p[m] = p[~m].mean(axis=0)
    for _ in range(6000):
        n = (np.roll(p, 1, 0) + np.roll(p, -1, 0) + np.roll(p, 1, 1) + np.roll(p, -1, 1)) / 4
        p[m] = n[m]
    a[y0:y1, x0:x1][m] = np.clip(p[m] + 0.5, 0, 255).astype('u1')


def main():
    for name, marks in MARKS.items():
        if not all(text in name for text in sys.argv[1:]):
            continue
        path = ART / name
        picture = Image.open(path)
        picture.load()
        a = np.array(picture)
        for shape, colour in marks:
            mask = Image.new('1', picture.size, 1 if shape is None else 0)
            if shape is not None:
                ImageDraw.Draw(mask).polygon([tuple(p) for p in shape], fill=1)
            mask = np.array(mask)
            if colour is None:
                smooth(a, mask)
            else:
                a[mask] = colour
        out = Image.fromarray(a)
        assert (out.size, out.mode) == (picture.size, picture.mode), name
        if picture.format == 'JPEG':
            out.save(path, 'JPEG', qtables=picture.quantization, subsampling=JpegImagePlugin.get_sampling(picture))
        else:
            out.save(path, 'PNG', optimize=True)
        print('painted', name, out.size, out.mode)


if __name__ == '__main__':
    main()
