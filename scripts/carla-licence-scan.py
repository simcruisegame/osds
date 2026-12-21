#!/usr/bin/env python3
"""Look through every fetched CARLA package for content whose terms may not be CARLA's CC BY 4.0.

Content/Carla/LICENSE.txt puts the whole folder under CC BY 4.0, but some assets were built from
other makers' material (data/carla/skip.json lists the known ones). This reads the bytes of each
.uasset and .uexp (names, import paths and source-file paths are stored there as text) and reports
each package that names a marker of third-party content: texture libraries (Textures.com,
Megascans/Quixel, Poliigon, CGTextures), tree generators (SpeedTree), stock-model sites, font
files, and brand or logo words.

Writes data/carla/licence-scan.json: per package the markers found. The knowledge map
(scripts/carla-asset-map.py) marks those packages unusable unless a reviewed note in
data/carla/licence-review.json clears them.

Usage: python scripts/carla-licence-scan.py [--content Content/Carla]
"""
from __future__ import annotations

import argparse
import json
import os
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MARKERS = {
    "texturescom": re.compile(rb"textures\s*\.?com|TexturesCom", re.I),
    "megascans": re.compile(rb"megascans|quixel|_2K_Albedo|_4K_Albedo|Fab\.com", re.I),
    "poliigon": re.compile(rb"poliigon", re.I),
    "cgtextures": re.compile(rb"cgtextures", re.I),
    "speedtree": re.compile(rb"speedtree|\.spt\b|\.st9\b", re.I),
    "stock_model": re.compile(rb"turbosquid|cgtrader|sketchfab|3dsky|evermotion", re.I),
    "font": re.compile(rb"\.ttf\b|\.otf\b|/Script/Engine\.Font\b|FontFace", re.I),
    "brand": re.compile(rb"logo|cocacola|coca-cola|pepsi|mcdonald|carlacola|marlboro|starbucks|\bads?_|advert", re.I),
    "ambientcg": re.compile(rb"ambientcg|cc0textures", re.I),
}


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--content", default=str(ROOT / "Content" / "Carla"))
    ap.add_argument("--out", default=str(ROOT / "data" / "carla" / "licence-scan.json"))
    a = ap.parse_args()
    content = Path(a.content)
    hits, scanned = {}, 0
    for dirpath, _, files in os.walk(content, followlinks=True):
        for f in files:
            if not f.endswith(".uasset"):
                continue
            base = os.path.join(dirpath, f[:-7])
            blob = b""
            for ext in (".uasset", ".uexp"):
                p = base + ext
                if os.path.exists(p) and os.path.getsize(p) < 64 * 1024 * 1024:
                    with open(p, "rb") as fh:
                        blob += fh.read()
            scanned += 1
            found = {}
            for name, pat in MARKERS.items():
                m = pat.findall(blob)
                if m:
                    found[name] = sorted({x.decode("latin-1") for x in m})[:6]
            if found:
                rel = os.path.relpath(base, content).replace(os.sep, "/")
                hits[rel] = found
    by = {}
    for found in hits.values():
        for k in found:
            by[k] = by.get(k, 0) + 1
    out = {"about": "Packages in Content/Carla whose bytes name a marker of third-party terms (scripts/carla-licence-scan.py). "
                    "A hit is a lead, not a verdict: data/carla/licence-review.json records the reviewed outcome.",
           "scanned": scanned, "by_marker": by, "hits": dict(sorted(hits.items()))}
    with open(a.out, "w", encoding="utf-8") as fh:
        json.dump(out, fh, indent=1)
    print(f"scanned {scanned} packages; {len(hits)} with markers {by} -> {a.out}")


if __name__ == "__main__":
    main()
