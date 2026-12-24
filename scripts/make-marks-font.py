#!/usr/bin/env python3
"""Makes data/fonts/osds-marks: the letters the menu font lacks.

Overpass has no Hawaiian okina (U+02BB, "Hana Highway, Ke'anae" on the map).
It has the left single quote (U+2018), which has the okina's shape. This takes
that one glyph from each weight into a small font of its own, under U+02BB.
The game asks these files for that letter only (OsdsUiTheme.cpp).

SIL Open Font License 1.1, as Overpass; the name is our own.
Run: python scripts/make-marks-font.py   (needs fonttools)
"""
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont

ROOT = Path(__file__).resolve().parent.parent
FONTS = ROOT / "data" / "fonts"
WEIGHTS = ("Regular", "SemiBold", "Bold", "ExtraBold", "Black")
OKINA, QUOTE = 0x02BB, 0x2018


def make(weight: str) -> Path:
    font = TTFont(FONTS / "overpass" / f"Overpass-{weight}.ttf", recalcTimestamp=False)
    options = subset.Options()
    options.layout_features = []
    options.name_IDs = [0, 1, 2, 3, 4, 6, 13, 14]
    options.notdef_outline = True
    chooser = subset.Subsetter(options)
    chooser.populate(unicodes=[QUOTE])
    chooser.subset(font)
    for table in font["cmap"].tables:
        if table.isUnicode():
            table.cmap = {OKINA: glyph for code, glyph in table.cmap.items() if code == QUOTE}
    name = f"OSDS Marks {weight}"
    for record in font["name"].names:
        if record.nameID == 0:
            record.string = record.toUnicode() + ". One glyph of it, changed by the OSDS contributors."
        elif record.nameID in (1, 3, 4):
            record.string = name
        elif record.nameID == 6:
            record.string = name.replace(" ", "")
    out = FONTS / "osds-marks" / f"OSDSMarks-{weight}.ttf"
    out.parent.mkdir(parents=True, exist_ok=True)
    font.save(out)
    return out


if __name__ == "__main__":
    for w in WEIGHTS:
        path = make(w)
        check = TTFont(path)
        code = check.getBestCmap()
        assert list(code) == [OKINA] and check["glyf"][code[OKINA]].numberOfContours > 0
        print(path.relative_to(ROOT), path.stat().st_size, "bytes")
