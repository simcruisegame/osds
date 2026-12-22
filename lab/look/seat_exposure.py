"""Reads one run of scripts/seat-exposure.ps1 (#286): the exposure lines of the logs and how much of each picture is
close to white. A run's folder holds <place>-<ahead|behind>/ with game.log and ab-<variant>.png.

    python lab/look/seat_exposure.py RUN_FOLDER

Bright is CIE L* over 85 (D65, sRGB). "sky" is the band of the picture from 5 to 35 % of its height and "road" the one from
42 to 55 %, both over the middle 60 % of the width: what the windscreen shows from the seat (estimate; a hill or a building
counts with the sky). Needs numpy and Pillow.
"""
import csv
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image

SKY, ROAD, BRIGHT = (0.05, 0.35), (0.42, 0.55), 85.0
LINE = re.compile(r"EXPOSURE ab-(\S+): metered (\S+) final (\S+) band (\S+)\.\.(\S+) bias (\S+) \| sun el (\S+) off view (\S+) (\w+) \| (.+?)\s*$")
FIELDS = ["view", "variant", "metered", "final", "low", "high", "bias", "sun_el", "sun_off", "sun", "state", "sky", "road"]


def lightness(rgb):
    """CIE L* of 8-bit sRGB pixels."""
    c = rgb.astype(np.float64) / 255.0
    lin = np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
    y = lin @ np.array([0.2126, 0.7152, 0.0722])
    return np.where(y > 216.0 / 24389.0, 116.0 * np.cbrt(y) - 16.0, y * 24389.0 / 27.0)


def bright_share(img, band):
    h, w = img.shape[:2]
    part = img[int(h * band[0]):int(h * band[1]), int(w * 0.2):int(w * 0.8), :3]
    return 100.0 * float((lightness(part) > BRIGHT).mean())


def read_run(folder):
    rows = []
    for view in sorted(p for p in Path(folder).iterdir() if p.is_dir()):
        log = view / "game.log"
        found = [LINE.search(x) for x in log.read_text(encoding="utf-8", errors="replace").splitlines()] if log.exists() else []
        for m in filter(None, found):
            png = view / f"ab-{m.group(1)}.png"
            shares = ["", ""]
            if png.exists():
                img = np.asarray(Image.open(png).convert("RGB"))
                shares = [f"{bright_share(img, SKY):.1f}", f"{bright_share(img, ROAD):.1f}"]
            rows.append(dict(zip(FIELDS, [view.name, *m.groups(), *shares])))
    return rows


def faults(rows, views=12):
    """Why the run cannot be judged: too few views, a view that does not face as named, an exposure not arrived."""
    out = []
    seen = {r["view"] for r in rows}
    if len(seen) < views:
        out.append(f"{len(seen)} views, not {views}")
    for r in rows:
        if not r["view"].endswith("-" + r["sun"]):
            out.append(f"{r['view']} {r['variant']}: the sun is {r['sun_off']} degrees off the view ({r['sun']})")
        if r["state"] != "settled":
            out.append(f"{r['view']} {r['variant']}: exposure {r['state']}")
        if not r["sky"]:
            out.append(f"{r['view']} {r['variant']}: no picture")
    return out


def main(folder):
    rows = read_run(folder)
    with open(Path(folder) / "exposure.csv", "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, FIELDS)
        w.writeheader()
        w.writerows(rows)
    print(f"{'view':28}{'variant':12}{'metered':>8}{'final':>7}{'top':>7}{'bias':>6}{'sun off':>8}{'sky>85':>8}{'road>85':>8}")
    for r in rows:
        print(f"{r['view']:28}{r['variant']:12}{r['metered']:>8}{r['final']:>7}{r['high']:>7}{r['bias']:>6}{r['sun_off']:>8}{r['sky']:>8}{r['road']:>8}")
    bad = faults(rows)
    for b in bad:
        print("NOT USABLE:", b)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
